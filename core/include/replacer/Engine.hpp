#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

#include "replacer/Bank.hpp"
#include "replacer/Features.hpp"
#include "replacer/MatchParams.hpp"
#include "replacer/Onsets.hpp"
#include "replacer/Pulse.hpp"

namespace replacer {

// Real-time mono matcher. Listens to the input, finds the closest sounds in the loaded
// banks and plays them in its place. Runs at 48 kHz; wrappers convert other host rates.
//
// Threading: process() and reset() belong to the audio thread and never allocate, lock or
// block. Everything marked "message thread" may be called from any one non-audio thread.
//
// Timing: output at time t depends only on input up to t, so the engine adds no buffering
// delay. A sustained sound is matched from the previous 42.7 ms and so is followed with
// roughly that lag; a transient is detected within ~1 ms and its replacement starts about
// 5 ms after it.
class Engine {
public:
    enum Slot { A = 0, B = 1 };

    Engine();
    ~Engine();
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    // ---- message thread ----
    // Puts a bank in slot A or B (nullptr empties it). Takes effect at the next block;
    // sounding grains finish on the bank they started from.
    void publishBank(int slot, std::shared_ptr<const Bank> bank);
    // Frees banks the audio thread no longer uses. Call periodically (e.g. from a timer).
    void collectGarbage();
    // Probability (0..1) that a new match is searched in bank B rather than A.
    void setCrossfade(float x) { crossfade_.store(x < 0.f ? 0.f : (x > 1.f ? 1.f : x), std::memory_order_relaxed); }
    void setControl(Control c, float v);
    // Stereo only: 0 places every grain where the input is panned; 1 scatters grains over the whole field.
    static constexpr int kLook = 96;          // limiter look-ahead window: 2 ms
    static constexpr float kCeiling = 0.98f;  // limiter ceiling, about -0.2 dBFS
    // Samples (at 48 kHz) by which the output lags the input because of the limiter's look-ahead.
    static constexpr int latencySamples() { return kLook - 1; }
    void setWidth(float w) { width_.store(w < 0.f ? 0.f : (w > 1.f ? 1.f : w), std::memory_order_relaxed); }
    // Seeds the random choice among close matches (for reproducible renders). Before processing.
    void setSeed(std::uint32_t seed) { rng_ = seed ? seed : 1u; }

    static constexpr int kKeep = 24;
    struct Cand {
        float cost;
        std::uint32_t unit;
    };
    // Weighted squared distance from `zq` to every unit; fills `top` (sorted, up to `keep`)
    // with the closest and returns how many. Exact, but skips blocks that cannot compete.
    static int search(const Bank& b, const float* zq, const float* w2, Cand* top, int keep);

    // ---- audio thread ----
    void process(const float* in, float* out, int n);
    // Matches on the mono sum. Each grain is panned to the input's estimated position (from the
    // L/R levels), plus a random offset scaled by the width. A mono input is therefore centred
    // at width 0 and scattered at width > 0. Do not mix with process() without a reset().
    void processStereo(const float* inL, const float* inR, float* outL, float* outR, int n);
    void reset();

private:
    struct Voice {
        const Bank* bank = nullptr;
        const std::int16_t* src = nullptr;
        int len = 0;          // grain length in samples
        float invLen = 0.f;
        bool attack = false;  // fast fade-in, then a slow fade-out (onset grains)
        float gain = 0.f;
        float weight = 1.f;   // share of the level normalization
        float panL = 1.f, panR = 1.f;
        int pos = 0;
        int fadeLeft = 0;  // > 0 while being choked
        bool active = false;
    };
    struct Mail {
        std::atomic<const Bank*> bank{nullptr};
        std::atomic<bool> pending{false};
    };
    // A nearest-neighbour search that can be spread over many audio samples. `pick` is where
    // a fresh match comes from; `cont` (optional) is the current bank, searched to decide
    // whether the sound it is playing should simply continue.
    struct SearchState {
        const Bank* bank = nullptr;
        float zq[kFeatureStride] = {};
        Cand top[kKeep] = {};
        int n = 0;
        float limit = 3.4e38f;
        std::size_t next = 0, blocks = 0;
    };
    struct Job {
        bool active = false;
        SearchState s[2];
        int count = 0, contIndex = -1, pickIndex = 0;
        std::uint32_t nxt = 0;  // the unit that would continue the current one
        float w2[kFeatureStride] = {};
        float smooth = 0.f, levelDb = 0.f;
        int k = 1;
        std::size_t perSample = 0;  // blocks to search per audio sample
    };
    struct Retired {
        std::shared_ptr<const Bank> bank;
        std::uint64_t at;
    };

    static constexpr int kMaxVoices = 24;
    static constexpr int kRingSize = 8192;
    static constexpr int kRecent = 16;
    // Searches up to this many blocks (~65k units, well under a millisecond) finish at once;
    // bigger ones are spread over the hop and applied at the next one.
    static constexpr std::size_t kSyncBlocks = 4096;

    void adoptMail();
    void refreshLength();
    void step(float x, float& outL, float& outR);
    void renderSample(float& l, float& r);
    void place(float& panL, float& panR, bool fresh);
    void hop();
    void onsetMatch();
    void detectOnset(float sample);
    void spawn(const Bank* bank, std::uint32_t unit, float gain, bool attack, int steps, bool fresh);
    int alignShift(const Bank* bank, std::uint32_t unit, int room) const;
    float envelope(const Voice& v, int pos) const;
    void track();
    int planFromSteadiness() const;
    void followPulse(float strength);
    std::uint32_t advance(const Bank* bank, std::uint32_t unit, int steps) const;
    void choke();
    void releaseVoice(Voice& v);
    void releaseAll();
    void normalize(const Bank& b, float* zq) const;
    void setCur(const Bank* bank, std::uint32_t unit);
    void clearCur();
    void applyMatch(const Bank* bank, std::uint32_t unit, float levelDb);
    static void beginSearch(SearchState& st, const Bank& bank, const float* zq);
    static void advanceSearch(SearchState& st, const float* w2, std::size_t maxBlocks);
    void advanceJob();
    void finishJob();
    void cancelJob();
    bool isRecent(const Bank* b, std::uint32_t u) const;
    void remember(const Bank* b, std::uint32_t u);
    std::uint32_t random();
    float uniform() { return static_cast<float>(random() >> 8) * (1.0f / 16777216.0f); }
    const Bank* chooseBank(bool needOnsets);
    // Applies the repeat penalty, then picks randomly among the best `k`. `map` translates
    // candidate units to bank units (onset pool) or is null.
    int pickCandidate(Cand* c, int n, const Bank* bank, int k, const std::uint32_t* map);

    // message-thread state
    std::mutex mutex_;
    std::shared_ptr<const Bank> owner_[2];
    std::vector<Retired> retired_;

    // shared
    Mail mail_[2];
    std::array<std::atomic<float>, kNumControls> controls_;
    std::atomic<float> crossfade_{0.f};
    std::atomic<float> width_{0.f};
    std::atomic<std::uint64_t> cycles_{0};

    // audio-thread state
    const Bank* slot_[2] = {nullptr, nullptr};
    std::array<Voice, kMaxVoices> voices_{};
    std::vector<float> ring_;
    std::vector<float> hann_, win_;
    std::uint64_t now_ = 0;
    int sinceHop_ = 0;
    int lengthMax_ = 1;    // Length control: the longest grain, in base grains
    float adapt_ = 1.f;    // Adapt control
    int planSteps_ = 1;    // length, in base grains, of the next grain
    int curSteps_ = 1;     // length of the grain that started the current chain: the next one follows it by this many units
    int hopTarget_ = kHop; // samples from one match decision to the next
    int curShift_ = 0;     // splice offset of the current chain, carried so continuations stay sample-aligned
    // Stationarity tracker: features every kHop samples; the smoothed change between them says how steady the input is.
    int trackSince_ = 0;
    bool haveTrack_ = false;
    float flux_ = 4.f, steady_ = 0.f;
    float tq_[kFeatureStride] = {}, prevTq_[kFeatureStride] = {};
    const Bank* curBank_ = nullptr;
    std::uint32_t curUnit_ = Bank::kNone;
    int hold_ = 0;
    const Bank* recentBank_[kRecent] = {};
    std::uint32_t recentUnit_[kRecent] = {};
    int recentAt_ = 0;
    std::uint32_t rng_ = 2463534242u;
    float freshness_ = 1.f;
    bool stereo_ = false;
    // Look-ahead peak limiter on the output (channels linked). A gain curve is the minimum of the required
    // gain over the look-ahead window, smoothed by a moving average of the same length, so the gain is
    // already down when a peak arrives. Releases over about 50 ms.
    friend struct EngineTestAccess;
    void limit(float& l, float& r);
    void resetLimiter();
    std::array<float, kLook> limDelayL_{}, limDelayR_{}, limNeed_{}, limMin_{};
    int limPos_ = 0;
    double limSum_ = 0.0;
    float limGain_ = 1.f;
    float levelL_ = 0.f, levelR_ = 0.f;  // smoothed L/R energy
    float scatter_ = 0.f;                // current random pan offset, kept while a chain continues

    FeatureExtractor extractor_;
    AttackDescriptor attack_;
    float q_[kFeatureStride] = {};
    Job job_;

    // fast onset path
    static constexpr int kBlock = 48;
    static constexpr int kHistory = 16;
    float blockAcc_ = 0.f;
    int blockCount_ = 0;
    float history_[kHistory] = {};
    int historyAt_ = 0;
    std::uint64_t lastOnset_ = 0;
    std::int64_t pendingAt_ = -1;
    std::vector<float> span_;

    // pulse following
    PulseTracker pulse_;
    FluxMeter flux_meter_;
    float fluxWin_[FluxMeter::kWindow] = {};
    int fluxSince_ = 0;
    float pulseAmt_ = 0.f;       // Pulse control
    std::atomic<float> pulseGrip_{0.f};
    bool forceDecide_ = false;   // a predicted beat passed without an onset: choose a fresh sound now
    double prevOff_ = 0.0;
    std::int64_t beatCheckAt_ = -1;
    std::uint64_t beatAt_ = 0;
public:
    // 0 when the input has no clear pulse, up to 1 when the pulse is locked firmly (for a UI indicator; any thread).
    float pulseGrip() const { return pulseGrip_.load(std::memory_order_relaxed); }
};

}  // namespace replacer
