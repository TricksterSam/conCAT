#include "replacer/Features.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

#include "pffft.h"

namespace replacer {

namespace {

constexpr double kPi = 3.14159265358979323846;

double hzToMel(double f)
{
    constexpr double fsp = 200.0 / 3.0, minLogHz = 1000.0, minLogMel = minLogHz / fsp;
    const double logstep = std::log(6.4) / 27.0;
    return f >= minLogHz ? minLogMel + std::log(f / minLogHz) / logstep : f / fsp;
}

double melToHz(double m)
{
    constexpr double fsp = 200.0 / 3.0, minLogHz = 1000.0, minLogMel = minLogHz / fsp;
    const double logstep = std::log(6.4) / 27.0;
    return m >= minLogMel ? minLogHz * std::exp(logstep * (m - minLogMel)) : m * fsp;
}

}  // namespace

// ---- HannSpectrum -----------------------------------------------------------

struct HannSpectrum::Impl {
    int n;
    PFFFT_Setup* setup;
    float* in;
    float* out;
    float* work;
    std::vector<float> window;

    explicit Impl(int size) : n(size)
    {
        if (!pffft_is_valid_size(size, PFFFT_REAL)) throw std::invalid_argument("unsupported FFT size");
        setup = pffft_new_setup(size, PFFFT_REAL);
        in = static_cast<float*>(pffft_aligned_malloc(sizeof(float) * size));
        out = static_cast<float*>(pffft_aligned_malloc(sizeof(float) * size));
        work = static_cast<float*>(pffft_aligned_malloc(sizeof(float) * size));
        window.resize(size);
        for (int i = 0; i < size; ++i) window[i] = static_cast<float>(0.5 - 0.5 * std::cos(2.0 * kPi * i / size));
    }
    ~Impl()
    {
        pffft_aligned_free(in);
        pffft_aligned_free(out);
        pffft_aligned_free(work);
        pffft_destroy_setup(setup);
    }
};

HannSpectrum::HannSpectrum(int n) : impl_(std::make_unique<Impl>(n)) {}
HannSpectrum::~HannSpectrum() = default;
int HannSpectrum::size() const { return impl_->n; }

void HannSpectrum::magnitude(const float* in, float* mag)
{
    Impl& m = *impl_;
    for (int i = 0; i < m.n; ++i) m.in[i] = in[i] * m.window[i];
    pffft_transform_ordered(m.setup, m.in, m.out, m.work, PFFFT_FORWARD);
    // Ordered real layout: [DC, Nyquist, re1, im1, re2, im2, ...]
    mag[0] = std::fabs(m.out[0]);
    mag[m.n / 2] = std::fabs(m.out[1]);
    for (int k = 1; k < m.n / 2; ++k) mag[k] = std::sqrt(m.out[2 * k] * m.out[2 * k] + m.out[2 * k + 1] * m.out[2 * k + 1]);
}

// ---- MelBank ----------------------------------------------------------------

MelBank::MelBank(int fftSize, double sampleRate, int bands)
{
    const int bins = fftSize / 2 + 1;
    std::vector<double> edges(bands + 2);
    const double lo = hzToMel(0.0), hi = hzToMel(sampleRate / 2.0);
    for (int i = 0; i < bands + 2; ++i) edges[i] = melToHz(lo + (hi - lo) * i / (bands + 1));

    bands_.resize(bands);
    for (int m = 0; m < bands; ++m) {
        const double a = edges[m], c = edges[m + 1], b = edges[m + 2];
        const double enorm = 2.0 / (b - a);
        std::vector<float> w(bins, 0.f);
        int first = -1, last = -1;
        for (int k = 0; k < bins; ++k) {
            const double f = k * sampleRate / fftSize;
            const double v = std::max(0.0, std::min((f - a) / (c - a), (b - f) / (b - c))) * enorm;
            w[k] = static_cast<float>(v);
            if (v > 0.0) { if (first < 0) first = k; last = k; }
        }
        if (first < 0) continue;
        bands_[m].first = first;
        bands_[m].weights.assign(w.begin() + first, w.begin() + last + 1);
    }
}

void MelBank::apply(const float* power, float* out) const
{
    for (std::size_t m = 0; m < bands_.size(); ++m) {
        const Band& b = bands_[m];
        float s = 0.f;
        for (std::size_t j = 0; j < b.weights.size(); ++j) s += b.weights[j] * power[b.first + j];
        out[m] = s;
    }
}

void melToDb(float* v, int n)
{
    float mx = -1e30f;
    for (int i = 0; i < n; ++i) {
        v[i] = 10.f * std::log10(std::max(v[i], 1e-10f));
        mx = std::max(mx, v[i]);
    }
    const float floorDb = mx - 80.f;
    for (int i = 0; i < n; ++i) v[i] = std::max(v[i], floorDb);
}

// ---- FeatureExtractor -------------------------------------------------------

struct FeatureExtractor::Impl {
    HannSpectrum spectrum{kGrain};
    MelBank mel{kGrain, kAnalysisRate, kMelBands};
    std::array<float, kGrain / 2 + 1> mag{};
    std::array<float, kGrain / 2 + 1> power{};
    std::array<float, kMelBands> bands{};
    std::array<float, kMfccCount * kMelBands> dct{};  // DCT-II, orthonormal

    Impl()
    {
        for (int k = 0; k < kMfccCount; ++k) {
            const double scale = std::sqrt((k == 0 ? 1.0 : 2.0) / kMelBands);
            for (int m = 0; m < kMelBands; ++m)
                dct[k * kMelBands + m] = static_cast<float>(scale * std::cos(kPi * (m + 0.5) * k / kMelBands));
        }
    }
};

FeatureExtractor::FeatureExtractor() : impl_(std::make_unique<Impl>()) {}
FeatureExtractor::~FeatureExtractor() = default;

void FeatureExtractor::extract(const float* g, float* out)
{
    Impl& s = *impl_;
    constexpr int bins = kGrain / 2 + 1;

    s.spectrum.magnitude(g, s.mag.data());

    float sum = 0.f, weighted = 0.f, logSum = 0.f;
    for (int k = 0; k < bins; ++k) {
        const float m = s.mag[k] + 1e-9f;
        s.power[k] = m * m;
        sum += m;
        weighted += static_cast<float>(k) * m;
        logSum += fastLog2(m);
    }
    const float centroidHz = weighted / sum * (static_cast<float>(kAnalysisRate) / kGrain);
    const float geoMean = std::exp2(logSum / bins);
    const float flatness = geoMean / (sum / bins);

    s.mel.apply(s.power.data(), s.bands.data());
    melToDb(s.bands.data(), kMelBands);
    for (int k = 0; k < kMfccCount; ++k) {
        float acc = 0.f;
        for (int m = 0; m < kMelBands; ++m) acc += s.dct[k * kMelBands + m] * s.bands[m];
        out[kFeatMfcc + k] = acc;
    }

    float energy = 0.f, headEnergy = 0.f, peak = 0.f;
    int peakAt = 0, crossings = 0;
    bool prevNeg = std::signbit(g[0]);
    for (int i = 0; i < kGrain; ++i) {
        const float v = g[i];
        energy += v * v;
        if (i < kAttackSamples) headEnergy += v * v;
        const float a = std::fabs(v);
        if (a > peak) { peak = a; peakAt = i; }
        const bool neg = std::signbit(v);
        crossings += neg != prevNeg;
        prevNeg = neg;
    }
    const float rms = std::sqrt(energy / kGrain);
    const float headRms = std::sqrt(headEnergy / kAttackSamples);
    const float tailRms = std::sqrt((energy - headEnergy) / (kGrain - kAttackSamples)) + 1e-6f;

    out[kFeatLoudness] = 20.f * std::log10(rms + 1e-6f);
    out[kFeatCentroid] = std::log(centroidHz);
    out[kFeatFlatness] = flatness;
    out[kFeatZeroCrossings] = static_cast<float>(crossings) / (kGrain - 1);
    out[kFeatAttackSharpness] = std::log(headRms / tailRms + 1e-3f);
    out[kFeatPeakPosition] = static_cast<float>(peakAt) / kGrain;
}

// ---- AttackDescriptor -------------------------------------------------------

struct AttackDescriptor::Impl {
    HannSpectrum spectrum{kAttackSpan};
    std::array<float, kAttackSpan / 2 + 1> mag{};
};

AttackDescriptor::AttackDescriptor() : impl_(std::make_unique<Impl>()) {}
AttackDescriptor::~AttackDescriptor() = default;

void AttackDescriptor::extract(const float* x, float* out)
{
    Impl& s = *impl_;
    constexpr int bins = kAttackSpan / 2 + 1;
    s.spectrum.magnitude(x, s.mag.data());
    float sum = 0.f, weighted = 0.f, logSum = 0.f;
    for (int k = 0; k < bins; ++k) {
        const float m = s.mag[k] + 1e-9f;
        sum += m;
        weighted += static_cast<float>(k) * m;
        logSum += fastLog2(m);
    }
    float energy = 0.f;
    int crossings = 0;
    bool prevNeg = std::signbit(x[0]);
    for (int i = 0; i < kAttackSpan; ++i) {
        energy += x[i] * x[i];
        const bool neg = std::signbit(x[i]);
        crossings += neg != prevNeg;
        prevNeg = neg;
    }
    out[kAtkLoudness] = 20.f * std::log10(std::sqrt(energy / kAttackSpan) + 1e-6f);
    out[kAtkCentroid] = std::log(weighted / sum * (static_cast<float>(kAnalysisRate) / kAttackSpan) + 1.f);
    out[kAtkFlatness] = std::exp2(logSum / bins) / (sum / bins);
    out[kAtkZeroCrossings] = static_cast<float>(crossings) / (kAttackSpan - 1);
}

}  // namespace replacer
