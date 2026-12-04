#include "replacer/Onsets.hpp"

#include <algorithm>
#include <cmath>

#include "replacer/Features.hpp"

namespace replacer {

namespace {

constexpr int kWin = 1024;
constexpr int kStep = 256;
constexpr int kBlock = 48;                 // 1 ms
constexpr int kRefineSpan = 6 * kStep;     // how far back from a detected frame to look for the attack
constexpr std::size_t kMinSpacing = 256;

// Parameters follow librosa's defaults, converted to frames at kStep.
constexpr int kPreMax = 6, kPostMax = 1, kPreAvg = 19, kPostAvg = 20, kWait = 6;

float blockRms(const float* x, std::size_t n)
{
    float e = 0.f;
    for (std::size_t i = 0; i < n; ++i) e += x[i] * x[i];
    return std::sqrt(e / static_cast<float>(n));
}

// Finds where the attack that produced a flux peak in the frame ending at `end` begins.
std::size_t refine(const float* x, std::size_t n, std::size_t end)
{
    end = std::min(end, n);
    const std::size_t start = end > std::size_t(kRefineSpan) ? end - kRefineSpan : 0;
    const std::size_t context = std::min<std::size_t>(start, 4 * kBlock);
    const std::size_t base = start - context;
    const std::size_t nb = (end - base) / kBlock;
    if (nb < 2) return start;

    std::vector<float> r(nb);
    for (std::size_t b = 0; b < nb; ++b) r[b] = blockRms(x + base + b * kBlock, kBlock);

    const std::size_t first = context / kBlock;
    std::size_t peak = first;
    for (std::size_t b = first; b < nb; ++b)
        if (r[b] > r[peak]) peak = b;
    const float baseline = *std::min_element(r.begin(), r.begin() + peak + 1);
    const float threshold = baseline + 0.1f * (r[peak] - baseline);

    std::size_t b = peak;
    while (b > 0 && r[b - 1] >= threshold) --b;
    const std::size_t at = base + b * kBlock;
    return at > std::size_t(kBlock) ? at - kBlock : 0;  // 1 ms of pre-roll
}

}  // namespace

struct OnsetDetector::Impl {
    HannSpectrum spectrum{kWin};
    MelBank mel{kWin, kAnalysisRate, kMelBands};
};

OnsetDetector::OnsetDetector() : impl_(std::make_unique<Impl>()) {}
OnsetDetector::~OnsetDetector() = default;

std::vector<std::size_t> OnsetDetector::detect(const float* x, std::size_t n)
{
    std::vector<std::size_t> result;
    if (n < std::size_t(kWin)) return result;
    Impl& s = *impl_;
    const std::size_t frames = (n - kWin) / kStep + 1;

    std::vector<float> db(frames * kMelBands);
    std::vector<float> mag(kWin / 2 + 1), power(kWin / 2 + 1);
    float loudest = -1e30f;
    for (std::size_t f = 0; f < frames; ++f) {
        s.spectrum.magnitude(x + f * kStep, mag.data());
        for (std::size_t k = 0; k < mag.size(); ++k) power[k] = mag[k] * mag[k];
        float* row = &db[f * kMelBands];
        s.mel.apply(power.data(), row);
        for (int m = 0; m < kMelBands; ++m) {
            row[m] = 10.f * std::log10(std::max(row[m], 1e-10f));
            loudest = std::max(loudest, row[m]);
        }
    }
    for (float& v : db) v = std::max(v, loudest - 80.f);

    // Positive spectral flux between consecutive frames, averaged over bands.
    std::vector<float> flux(frames, 0.f);
    for (std::size_t f = 1; f < frames; ++f) {
        float sum = 0.f;
        for (int m = 0; m < kMelBands; ++m) sum += std::max(0.f, db[f * kMelBands + m] - db[(f - 1) * kMelBands + m]);
        flux[f] = sum / kMelBands;
    }
    const float lo = *std::min_element(flux.begin(), flux.end());
    const float hi = *std::max_element(flux.begin(), flux.end());
    if (hi - lo <= 0.f) return result;
    for (float& v : flux) v = (v - lo) / (hi - lo);

    long lastPeak = -1000000;
    for (long i = 0; i < static_cast<long>(frames); ++i) {
        const long maxLo = std::max(0L, i - kPreMax), maxHi = std::min<long>(frames, i + kPostMax);
        float localMax = 0.f;
        for (long j = maxLo; j < maxHi; ++j) localMax = std::max(localMax, flux[j]);
        if (flux[i] < localMax) continue;

        const long avgLo = std::max(0L, i - kPreAvg), avgHi = std::min<long>(frames, i + kPostAvg);
        float mean = 0.f;
        for (long j = avgLo; j < avgHi; ++j) mean += flux[j];
        mean /= static_cast<float>(avgHi - avgLo);
        if (flux[i] < mean + delta_ || i <= lastPeak + kWait) continue;

        lastPeak = i;
        result.push_back(refine(x, n, static_cast<std::size_t>(i) * kStep + kWin));
    }

    std::sort(result.begin(), result.end());
    std::vector<std::size_t> spaced;
    for (std::size_t p : result)
        if (spaced.empty() || p - spaced.back() >= kMinSpacing) spaced.push_back(p);
    return spaced;
}

bool beginsWithAttack(const float* x, std::size_t n)
{
    constexpr std::size_t block = 480;
    if (n < block) return false;
    const float head = blockRms(x, block);
    float loudest = 0.f;
    for (std::size_t i = 0; i + block <= n; i += block) loudest = std::max(loudest, blockRms(x + i, block));
    return head > 1e-4f && head >= 0.1f * loudest;
}

}  // namespace replacer
