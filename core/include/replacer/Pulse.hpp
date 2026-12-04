#pragma once
#include <array>
#include <cstdint>

namespace replacer {

// Follows the pulse of the input: it looks at how the onset strength repeats (autocorrelation over the last ~6 s),
// picks the shortest period that is clearly there, and works out where the next beats fall. It locks when the
// repetition is strong and relaxes when it fades, so irregular or sustained material is left alone.
// Fixed size, no allocation. The autocorrelation is computed a few lags per call so no call takes long.
// Onset strength from the spectrum: how much the log magnitude rose since the previous frame, summed over all
// bins, then scaled to the recent level. Far more reliable than broadband energy on a full mix, where the beat is
// masked by sustained sounds. Call process() every 4 ms with the latest kWindow samples.
class FluxMeter {
public:
    static constexpr int kWindow = 1024;
    FluxMeter();
    ~FluxMeter();
    FluxMeter(const FluxMeter&) = delete;
    FluxMeter& operator=(const FluxMeter&) = delete;
    void reset();
    // `window` holds kWindow consecutive samples, oldest first. Returns 0 (nothing) .. 4 (very strong onset).
    float process(const float* window);

private:
    void* setup_ = nullptr;
    float *in_ = nullptr, *out_ = nullptr, *work_ = nullptr;
    std::array<float, kWindow> hann_{};
    std::array<float, kWindow / 2> prev_{};
    float base_ = 0.f, peak_ = 0.f;
    bool havePrev_ = false;
};

class PulseTracker {
public:
    static constexpr int kBinSamples = 192;   // 4 ms
    static constexpr int kBins = 1536;        // 6.1 s of history
    static constexpr int kMinLag = 25;        // 100 ms
    static constexpr int kMaxLag = 250;       // 1 s
    static constexpr float kLockOn = 0.30f;   // repetition strength needed to lock
    static constexpr float kLockOff = 0.17f;  // below this for a while it relaxes

    void reset();

    // Call once per 48-sample block with the onset strength (0 = nothing, ~1 = clear rise) and the sample clock.
    void push(float strength, std::uint64_t nowSamples);

    bool locked() const { return locked_; }
    // 0 when relaxed, rising to 1 as the repetition gets stronger than the lock threshold.
    float grip() const { return grip_; }
    float confidence() const { return conf_; }
    double periodSamples() const { return period_; }

    // Samples from `now` to the nearest predicted beat (negative if that beat is already past). Meaningful when locked.
    double offsetToBeat(std::uint64_t now) const;
    // Samples until the next beat strictly after `now`.
    double untilNextBeat(std::uint64_t now) const;

    // A detected onset at `now` pulls the beat grid toward it a little (only when it is near a predicted beat).
    void nudge(std::uint64_t now);

private:
    void evaluate(std::uint64_t now);

    std::array<float, kBins> x_{};   // ring of onset strength per bin
    int at_ = 0;                     // next write position
    int binCount_ = 0, filled_ = 0;
    float binMax_ = 0.f, carry_ = 0.f;
    std::array<float, kMaxLag + 2> r_{};
    int lagDone_ = kMaxLag + 1;      // autocorrelation progress; > kMaxLag means idle
    float mean_ = 0.f, var_ = 0.f;
    int sinceEval_ = 0;
    int above_ = 0, below_ = 0;
    bool locked_ = false;
    float conf_ = 0.f, grip_ = 0.f;
    double period_ = 0.0;
    double lastBeat_ = 0.0;          // sample time of a beat on the grid
    bool haveBeat_ = false;
};

}  // namespace replacer
