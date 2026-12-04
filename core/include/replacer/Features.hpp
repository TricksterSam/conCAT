#pragma once
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

#include "replacer/MatchParams.hpp"

namespace replacer {

constexpr int kAnalysisRate = 48000;
constexpr int kGrain = 2048;        // samples per analysis grain (42.7 ms)
constexpr int kHop = kGrain / 4;    // 4x overlap
constexpr int kAttackSamples = 960; // 20 ms: window for the attack descriptors
constexpr int kMelBands = 40;
constexpr int kMfccCount = 13;

// Bump whenever a feature's definition changes; databases record it.
constexpr std::uint32_t kFeatureSetVersion = 1;

// Feature layout. The order is stored in databases and must not change without
// bumping kFeatureSetVersion.
enum Feature {
    kFeatMfcc = 0,  // 13 coefficients: tone
    kFeatLoudness = 13,
    kFeatCentroid = 14,  // log spectral centroid
    kFeatFlatness = 15,
    kFeatZeroCrossings = 16,
    kFeatAttackSharpness = 17,  // log(rms of first 20 ms / rms of the rest)
    kFeatPeakPosition = 18,     // position of the peak sample, 0..1
    kFeatureCount = 19
};

// Padded row length used for matching so rows vectorize cleanly.
constexpr int kFeatureStride = 20;

// Short-window descriptor of the first few milliseconds of a sound. It lets a transient
// be matched ~5 ms after it starts, long before a full 2048-sample grain is available.
constexpr int kAttackSpan = 256;  // samples analyzed after an onset (5.3 ms)
constexpr int kAttackLead = 48;   // pre-roll: onset units start 1 ms before the detected onset
enum AttackFeature { kAtkLoudness = 0, kAtkCentroid, kAtkFlatness, kAtkZeroCrossings, kAttackFeatureCount };

// Expands the user-facing controls into one weight per feature.
inline void featureWeights(const MatchParams& p, float* w)
{
    for (int i = 0; i < kMfccCount; ++i) w[kFeatMfcc + i] = p.get(Tone);
    w[kFeatLoudness] = p.get(Loudness);
    w[kFeatCentroid] = w[kFeatFlatness] = w[kFeatZeroCrossings] = p.get(Brightness);
    w[kFeatAttackSharpness] = w[kFeatPeakPosition] = p.get(Attack);
}

// log2 within ~2e-4 for positive normal floats; identical on every platform.
inline float fastLog2(float x)
{
    std::uint32_t i;
    std::memcpy(&i, &x, 4);
    const float e = static_cast<float>(static_cast<int>((i >> 23) & 255) - 127);
    i = (i & 0x7FFFFFu) | 0x3F800000u;
    float m;
    std::memcpy(&m, &i, 4);
    const float p = -2.49677377f + (4.02837277f + (-2.0810602f + (0.62881573f - 0.07915037f * m) * m) * m) * m;
    return p + e;
}

// Hann-windowed magnitude spectrum of a real signal (periodic Hann).
class HannSpectrum {
public:
    explicit HannSpectrum(int n);  // n: power of two, at least 32
    ~HannSpectrum();
    HannSpectrum(const HannSpectrum&) = delete;
    HannSpectrum& operator=(const HannSpectrum&) = delete;

    int size() const;
    int bins() const { return size() / 2 + 1; }
    // `in` holds size() samples; `mag` receives bins() values. Does not allocate.
    void magnitude(const float* in, float* mag);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Triangular mel filterbank with Slaney scale and area normalization.
class MelBank {
public:
    MelBank(int fftSize, double sampleRate, int bands);
    int bands() const { return static_cast<int>(bands_.size()); }
    // power: fftSize/2+1 bins. out: bands() energies.
    void apply(const float* power, float* out) const;

private:
    struct Band {
        int first = 0;
        std::vector<float> weights;
    };
    std::vector<Band> bands_;
};

// 10*log10 with a 1e-10 floor, then floored at 80 dB below the loudest band.
void melToDb(float* bands, int n);

// Computes the kFeatureCount features of one grain. Used for both database
// analysis and live input, so the two always agree. One instance per thread.
class FeatureExtractor {
public:
    FeatureExtractor();
    ~FeatureExtractor();
    FeatureExtractor(const FeatureExtractor&) = delete;
    FeatureExtractor& operator=(const FeatureExtractor&) = delete;

    // grain: kGrain samples at kAnalysisRate. out: kFeatureCount floats. Does not allocate.
    void extract(const float* grain, float* out);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Computes the kAttackFeatureCount descriptors of a kAttackSpan-sample span. One per thread.
class AttackDescriptor {
public:
    AttackDescriptor();
    ~AttackDescriptor();
    AttackDescriptor(const AttackDescriptor&) = delete;
    AttackDescriptor& operator=(const AttackDescriptor&) = delete;
    void extract(const float* span, float* out);  // does not allocate

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace replacer
