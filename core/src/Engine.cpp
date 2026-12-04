#include "replacer/Engine.hpp"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>

namespace replacer {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr float kGateDb = -70.f;        // input quieter than this triggers nothing
constexpr float kRepeatPenalty = 1.0f;  // cost added to a recently used unit at Freshness 1
constexpr float kMaxGain = 8.0f;        // level-matching limit (+18 dB)
constexpr float kNormFloor = 1.0f;      // below this summed envelope a grain is left to fade on its own
constexpr int kAlignRange = 384;        // splice search: up to 8 ms later in the source
constexpr int kAlignSpan = 256;         // samples compared at a splice
constexpr float kFluxLow = 0.9f;        // smoothed feature change per 512 samples that still counts as steady (steady tones and cello notes sit below it)
constexpr float kFluxHigh = 2.2f;       // ... and as fully changing
constexpr int kChokeSamples = 96;       // 2 ms fade for grains cut off by an onset
constexpr int kOnsetHold = 2;           // hops that follow an onset unit's natural continuation
constexpr float kOnsetRatio = 7.9f;     // block energy rise (+9 dB) over the recent average
constexpr float kOnsetFloor = 1e-6f;    // block RMS must also exceed -60 dBFS
constexpr std::uint64_t kOnsetRefractory = 1440;  // 30 ms
constexpr std::uint64_t kFluxLag = 320;          // 6.7 ms

float dbToGain(float db) { return std::min(std::pow(10.0f, db * 0.05f), kMaxGain); }

}  // namespace

Engine::Engine()
{
    for (int c = 0; c < kNumControls; ++c) controls_[c].store(kControls[c].def);
    ring_.assign(kRingSize, 0.f);
    resetLimiter();
    win_.assign(kGrain, 0.f);
    span_.assign(kAttackSpan, 0.f);
    hann_.resize(kGrain + 1);  // one period, plus a guard point for interpolation
    for (int i = 0; i <= kGrain; ++i) hann_[i] = static_cast<float>(0.5 - 0.5 * std::cos(2.0 * kPi * i / kGrain));
}

Engine::~Engine()
{
    cancelJob();
    clearCur();
    releaseAll();
    for (auto& s : slot_)
        if (s) s->refs.fetch_sub(1);
}

void Engine::setControl(Control c, float v)
{
    MatchParams p;
    p.set(c, v);
    controls_[c].store(p.get(c), std::memory_order_relaxed);
}

// ---- bank handoff -----------------------------------------------------------

void Engine::publishBank(int slot, std::shared_ptr<const Bank> bank)
{
    if (slot < 0 || slot > 1) return;
    std::lock_guard<std::mutex> lock(mutex_);
    if (owner_[slot]) retired_.push_back({owner_[slot], cycles_.load()});
    owner_[slot] = bank;
    mail_[slot].bank.store(bank.get());
    mail_[slot].pending.store(true);
}

void Engine::collectGarbage()
{
    std::lock_guard<std::mutex> lock(mutex_);
    const std::uint64_t cycles = cycles_.load();
    retired_.erase(std::remove_if(retired_.begin(), retired_.end(),
                                  [&](const Retired& r) {
                                      // Two audio callbacks after retirement the audio thread can no
                                      // longer pick the bank up from a mailbox.
                                      return cycles >= r.at + 2 && r.bank->refs.load() == 0 &&
                                             mail_[0].bank.load() != r.bank.get() &&
                                             mail_[1].bank.load() != r.bank.get();
                                  }),
                   retired_.end());
}

void Engine::adoptMail()
{
    for (int s = 0; s < 2; ++s) {
        if (!mail_[s].pending.load()) continue;
        const Bank* b = mail_[s].bank.load();
        if (b) b->refs.fetch_add(1);
        if (slot_[s]) slot_[s]->refs.fetch_sub(1);
        slot_[s] = b;
        mail_[s].pending.store(false);
    }
}

// ---- voices -----------------------------------------------------------------

void Engine::releaseVoice(Voice& v)
{
    if (v.bank) v.bank->refs.fetch_sub(1);
    v = Voice{};
}

void Engine::releaseAll()
{
    for (auto& v : voices_)
        if (v.active) releaseVoice(v);
}

// Equal-power pan for a new grain. `fresh` draws a new random offset; a continuing chain keeps its own.
void Engine::place(float& panL, float& panR, bool fresh)
{
    if (!stereo_) {
        panL = panR = 1.f;
        return;
    }
    const float width = width_.load(std::memory_order_relaxed);
    if (fresh) scatter_ = width * (2.f * uniform() - 1.f);
    float p = 0.f;
    if (levelL_ + levelR_ > 1e-12f) p = std::atan2(std::sqrt(levelR_), std::sqrt(levelL_)) * (4.f / 3.14159265f) - 1.f;
    p += width > 0.f ? scatter_ : 0.f;
    if (p > 1.f) p = 2.f - p;  // reflect rather than pile up at the edges
    if (p < -1.f) p = -2.f - p;
    p = std::max(-1.f, std::min(1.f, p));
    const float a = (p + 1.f) * 0.78539816f;
    panL = std::cos(a);
    panR = std::sin(a);
}

// The unit `steps` hops further along the same sound, or kNone.
std::uint32_t Engine::advance(const Bank* bank, std::uint32_t unit, int steps) const
{
    for (int i = 0; i < steps && unit != Bank::kNone; ++i) unit = bank->next[unit];
    return unit;
}

float Engine::envelope(const Voice& v, int pos) const
{
    // The envelope is one Hann period stretched over the grain, whatever its length.
    const float ph = static_cast<float>(pos) * v.invLen;
    if (v.attack && ph < 0.5f) return std::min(1.0f, static_cast<float>(pos) * (1.0f / 48.0f));  // onset: 1 ms fade-in, then flat
    const float x = ph * static_cast<float>(kGrain);
    const int i = static_cast<int>(x);
    return hann_[i] + (hann_[i + 1] - hann_[i]) * (x - static_cast<float>(i));
}

// Splice alignment: the best start for a new grain within kAlignRange samples of the unit's start, judged by
// how well its first samples line up with what the sounding grains are about to play. Without this, two
// sounds that overlap while fading can be out of phase and partly cancel, which is heard as a hollow seam.
int Engine::alignShift(const Bank* bank, std::uint32_t unit, int room) const
{
    const int range = std::min(kAlignRange, room - kAlignSpan);
    if (range < 2) return 0;
    float target[kAlignSpan] = {};
    float energy = 0.f;
    for (const auto& v : voices_) {
        if (!v.active || v.fadeLeft > 0) continue;
        const int n = std::min(kAlignSpan, v.len - v.pos);
        for (int i = 0; i < n; ++i)
            target[i] += v.gain * envelope(v, v.pos + i) * static_cast<float>(v.src[v.pos + i]);
    }
    for (float t : target) energy += t * t;
    if (energy < 1e-3f) return 0;  // nothing playing to line up with

    const std::int16_t* src = bank->audio.data() + bank->audioStart[unit];
    int best = 0;
    float bestScore = -1e30f;
    auto score = [&](int d) {
        float dot = 0.f, e = 1e-3f;
        for (int i = 0; i < kAlignSpan; ++i) {
            const float c = static_cast<float>(src[d + i]);
            dot += c * target[i];
            e += c * c;
        }
        return dot > 0.f ? dot * dot / e : -e * 1e-9f;  // normalized correlation, negative ones never win
    };
    for (int d = 0; d <= range; d += 2) {
        const float sc = score(d);
        if (sc > bestScore) { bestScore = sc; best = d; }
    }
    for (int d = std::max(0, best - 1); d <= std::min(range, best + 1); ++d) {
        const float sc = score(d);
        if (sc > bestScore) { bestScore = sc; best = d; }
    }
    return bestScore > 0.f ? best : 0;
}

void Engine::spawn(const Bank* bank, std::uint32_t unit, float gain, bool attack, int steps, bool fresh)
{
    // How much of the file is left from this unit decides how far a splice may move and how long the grain can be.
    int room = steps * kGrain;
    int shift = 0;
    if (bank->audioEnd.size() == bank->count) {
        room = std::min<int>(room, static_cast<int>(bank->audioEnd[unit] - bank->audioStart[unit]));
        // A new sound is spliced in phase with what is playing; a continuation keeps its chain's offset.
        if (!attack) shift = fresh ? alignShift(bank, unit, room) : curShift_;
        shift = std::max(0, std::min(shift, room - 64));
    }

    Voice* slot = nullptr;
    for (auto& v : voices_)
        if (!v.active) { slot = &v; break; }
    if (!slot) {  // all busy: replace the grain that is furthest along
        slot = &voices_[0];
        for (auto& v : voices_)
            if (v.pos > slot->pos) slot = &v;
        releaseVoice(*slot);
    }
    bank->refs.fetch_add(1);
    slot->bank = bank;
    slot->src = bank->audio.data() + bank->audioStart[unit] + shift;
    const int len = std::max(room - shift, 64);
    slot->len = len;
    slot->invLen = 1.0f / static_cast<float>(len);
    slot->attack = attack;
    slot->weight = attack ? 2.f : 1.f;  // an onset grain stands alone at half level, as it always has
    slot->gain = gain;
    place(slot->panL, slot->panR, fresh);
    slot->pos = 0;
    slot->fadeLeft = 0;
    slot->active = true;
    curShift_ = shift;
}

void Engine::choke()
{
    for (auto& v : voices_)
        if (v.active && v.fadeLeft == 0) v.fadeLeft = kChokeSamples;
}

void Engine::renderSample(float& outL, float& outR)
{
    float accL = 0.f, accR = 0.f, sumW = 0.f;
    for (auto& v : voices_) {
        if (!v.active) continue;
        float w = envelope(v, v.pos);
        bool last = ++v.pos >= v.len;
        if (v.fadeLeft > 0) {
            w *= static_cast<float>(v.fadeLeft) * (1.0f / kChokeSamples);
            last |= --v.fadeLeft == 0;
        }
        sumW += w * v.weight;
        const float y = v.gain * w * static_cast<float>(v.src[v.pos - 1]) * (1.0f / 32768.0f);
        accL += y * v.panL;
        accR += y * v.panR;
        if (last) releaseVoice(v);
    }
    // The output is the average of the sounding grains, weighted by their envelopes: whatever the lengths and
    // overlaps, the level stays constant instead of swelling or dipping as grains come and go.
    const float norm = 1.0f / std::max(sumW, kNormFloor);
    outL = accL * norm;
    outR = accR * norm;
}

// ---- matching ---------------------------------------------------------------

std::uint32_t Engine::random()
{
    rng_ ^= rng_ << 13;
    rng_ ^= rng_ >> 17;
    rng_ ^= rng_ << 5;
    return rng_;
}

bool Engine::isRecent(const Bank* b, std::uint32_t u) const
{
    for (int i = 0; i < kRecent; ++i)
        if (recentBank_[i] == b && recentUnit_[i] == u) return true;
    return false;
}

void Engine::remember(const Bank* b, std::uint32_t u)
{
    recentBank_[recentAt_] = b;
    recentUnit_[recentAt_] = u;
    recentAt_ = (recentAt_ + 1) % kRecent;
}

void Engine::normalize(const Bank& b, float* zq) const
{
    for (int i = 0; i < kFeatureCount; ++i) zq[i] = (q_[i] - b.mean[i]) / b.stddev[i];
    for (int i = kFeatureCount; i < kFeatureStride; ++i) zq[i] = 0.f;
}

namespace {

// Four independent accumulators let the compiler use SIMD without reordering the sums.
inline float partialCost(const float* row, const float* zq, const float* w2, int from, int to)
{
    float a[4] = {0.f, 0.f, 0.f, 0.f};
    for (int i = from; i < to; i += 4)
        for (int l = 0; l < 4; ++l) {
            const float d = row[i + l] - zq[i + l];
            a[l] += w2[i + l] * d * d;
        }
    return (a[0] + a[1]) + (a[2] + a[3]);
}

}  // namespace

void Engine::beginSearch(SearchState& st, const Bank& bank, const float* zq)
{
    st.bank = &bank;
    std::copy(zq, zq + kFeatureStride, st.zq);
    st.n = 0;
    st.limit = FLT_MAX;
    st.next = 0;
    st.blocks = (bank.count + kBankBlock - 1) / kBankBlock;
}

// Searches the next `maxBlocks` blocks. Blocks whose bounding box cannot beat the current
// worst kept candidate are skipped without looking at their units.
void Engine::advanceSearch(SearchState& st, const float* w2, std::size_t maxBlocks)
{
    const Bank& b = *st.bank;
    const float* zq = st.zq;
    const std::size_t stop = std::min(st.blocks, st.next + maxBlocks);
    for (std::size_t blk = st.next; blk < stop; ++blk) {
        if (st.n == kKeep) {
            const float* lo = &b.blockMin[blk * kFeatureStride];
            const float* hi = &b.blockMax[blk * kFeatureStride];
            float bound[4] = {0.f, 0.f, 0.f, 0.f};
            for (int i = 0; i < kFeatureStride; i += 4)
                for (int l = 0; l < 4; ++l) {
                    const float d = std::max(0.f, std::max(lo[i + l] - zq[i + l], zq[i + l] - hi[i + l]));
                    bound[l] += w2[i + l] * d * d;
                }
            if ((bound[0] + bound[1]) + (bound[2] + bound[3]) >= st.limit) continue;
        }
        const std::size_t first = blk * kBankBlock, last = std::min(b.count, first + kBankBlock);
        const float* row = b.z.data() + first * kFeatureStride;
        for (std::size_t u = first; u < last; ++u, row += kFeatureStride) {
            float s = partialCost(row, zq, w2, 0, 12);
            if (s >= st.limit) continue;
            s += partialCost(row, zq, w2, 12, kFeatureStride);
            if (s >= st.limit) continue;
            int pos = st.n < kKeep ? st.n++ : kKeep - 1;
            while (pos > 0 && st.top[pos - 1].cost > s) {
                st.top[pos] = st.top[pos - 1];
                --pos;
            }
            st.top[pos] = {s, static_cast<std::uint32_t>(u)};
            if (st.n == kKeep) st.limit = st.top[kKeep - 1].cost;
        }
    }
    st.next = stop;
}

int Engine::search(const Bank& b, const float* zq, const float* w2, Cand* top, int keep)
{
    auto st = std::make_unique<SearchState>();
    beginSearch(*st, b, zq);
    advanceSearch(*st, w2, st->blocks);
    const int n = std::min(st->n, keep);
    std::copy(st->top, st->top + n, top);
    return n;
}

int Engine::pickCandidate(Cand* c, int n, const Bank* bank, int k, const std::uint32_t* map)
{
    for (int i = 0; i < n; ++i)
        if (isRecent(bank, map ? map[c[i].unit] : c[i].unit)) c[i].cost += kRepeatPenalty * freshness_;
    std::sort(c, c + n, [](const Cand& a, const Cand& b) { return a.cost < b.cost; });
    k = std::max(1, std::min(k, n));
    return k > 1 ? static_cast<int>(random() % static_cast<std::uint32_t>(k)) : 0;
}

const Bank* Engine::chooseBank(bool needOnsets)
{
    const Bank* pick;
    if (!slot_[B]) pick = slot_[A];
    else if (!slot_[A]) pick = slot_[B];
    else pick = uniform() < crossfade_.load(std::memory_order_relaxed) ? slot_[B] : slot_[A];
    if (pick && needOnsets && pick->onsetUnits.empty()) {
        const Bank* other = pick == slot_[A] ? slot_[B] : slot_[A];
        pick = other && !other->onsetUnits.empty() ? other : nullptr;
    }
    return pick;
}

void Engine::setCur(const Bank* bank, std::uint32_t unit)
{
    if (bank) bank->refs.fetch_add(1);
    if (curBank_) curBank_->refs.fetch_sub(1);
    curBank_ = bank;
    curUnit_ = bank ? unit : Bank::kNone;
}

void Engine::clearCur() { setCur(nullptr, Bank::kNone); }

void Engine::applyMatch(const Bank* bank, std::uint32_t unit, float levelDb)
{
    const bool continues = curBank_ == bank && curUnit_ != Bank::kNone && advance(bank, curUnit_, curSteps_) == unit;
    setCur(bank, unit);
    remember(bank, unit);
    spawn(bank, unit, dbToGain(levelDb - bank->loudnessDb[unit]), false, planSteps_, !continues);
    curSteps_ = planSteps_;
    hopTarget_ = planSteps_ * kHop;
}

void Engine::cancelJob()
{
    if (!job_.active) return;
    for (int i = 0; i < job_.count; ++i) job_.s[i].bank->refs.fetch_sub(1);
    job_.active = false;
}

// Turns finished searches into a grain: continue the sound that is playing if its next
// unit is nearly as good as the best match, otherwise choose among the closest.
void Engine::finishJob()
{
    Job& j = job_;
    bool done = false;
    if (j.contIndex >= 0) {
        const SearchState& c = j.s[j.contIndex];
        float cn = 0.f;
        const float* row = c.bank->z.data() + std::size_t(j.nxt) * kFeatureStride;
        for (int i = 0; i < kFeatureStride; ++i) {
            const float d = row[i] - c.zq[i];
            cn += j.w2[i] * d * d;
        }
        if (c.n > 0 && cn <= c.top[0].cost * (1.f + j.smooth) + j.smooth) {
            applyMatch(c.bank, j.nxt, j.levelDb);
            done = true;
        }
    }
    if (!done) {
        SearchState& p = j.s[j.pickIndex];
        if (p.n > 0) {
            const int idx = pickCandidate(p.top, p.n, p.bank, j.k, nullptr);
            applyMatch(p.bank, p.top[idx].unit, j.levelDb);
        }
    }
    cancelJob();
}

void Engine::advanceJob()
{
    std::size_t budget = job_.perSample;
    for (int i = 0; i < job_.count && budget > 0; ++i) {
        SearchState& st = job_.s[i];
        const std::size_t todo = std::min(budget, st.blocks - st.next);
        advanceSearch(st, job_.w2, todo);
        budget -= todo;
    }
}

void Engine::hop()
{
    // Steady input gets long grains, but a grain may be at most twice as long as the one before it so a chain grows gradually.
    planSteps_ = planFromSteadiness();
    if (adapt_ > 0.f) planSteps_ = std::min(planSteps_, std::max(1, 2 * curSteps_));
    if (job_.active) finishJob();  // large banks: the search started one hop ago

    for (int i = 0; i < kGrain; ++i) win_[i] = ring_[(now_ - kGrain + i) & (kRingSize - 1)];
    extractor_.extract(win_.data(), q_);
    if (q_[kFeatLoudness] < kGateDb) {  // silence: let the grains die away and start fresh
        clearCur();
        hold_ = 0;
        hopTarget_ = kHop;
        return;
    }
    if (!slot_[A] && !slot_[B]) return;

    MatchParams p;
    for (int c = 0; c < kNumControls; ++c) p.v[c] = controls_[c].load(std::memory_order_relaxed);
    freshness_ = p.get(Freshness);
    const float levelDb = q_[kFeatLoudness];

    // Right after an onset the unit that started it simply plays on.
    if (hold_ > 0) {
        const std::uint32_t nxt = curBank_ ? advance(curBank_, curUnit_, curSteps_) : Bank::kNone;
        --hold_;
        if (nxt != Bank::kNone) {
            applyMatch(curBank_, nxt, levelDb);
            return;
        }
        hold_ = 0;
    }

    const Bank* pick = chooseBank(false);
    if (!pick) return;

    Job& j = job_;
    j.count = 0;
    j.contIndex = -1;
    j.smooth = p.get(Smoothness);
    j.k = p.candidates();
    j.levelDb = levelDb;
    float w[kFeatureCount];
    featureWeights(p, w);
    for (int i = 0; i < kFeatureStride; ++i) j.w2[i] = i < kFeatureCount ? w[i] * w[i] : 0.f;

    if (curBank_ && curUnit_ != Bank::kNone) {
        const std::uint32_t nxt = advance(curBank_, curUnit_, curSteps_);
        const float xf = !slot_[B] ? 0.f : (!slot_[A] ? 1.f : crossfade_.load(std::memory_order_relaxed));
        // The current bank may keep playing only while the crossfade still gives it a chance.
        const float chance = (slot_[A] == curBank_ ? 1.f - xf : 0.f) + (slot_[B] == curBank_ ? xf : 0.f);
        if (nxt != Bank::kNone && chance > 0.f) {
            float zq[kFeatureStride];
            normalize(*curBank_, zq);
            beginSearch(j.s[j.count], *curBank_, zq);
            j.contIndex = j.count++;
            j.nxt = nxt;
        }
    }
    if (j.contIndex >= 0 && pick == curBank_) {
        j.pickIndex = j.contIndex;
    } else {
        float zq[kFeatureStride];
        normalize(*pick, zq);
        beginSearch(j.s[j.count], *pick, zq);
        j.pickIndex = j.count++;
    }

    std::size_t total = 0;
    for (int i = 0; i < j.count; ++i) {
        j.s[i].bank->refs.fetch_add(1);
        total += j.s[i].blocks;
    }
    j.active = true;
    if (total <= kSyncBlocks) {
        for (int i = 0; i < j.count; ++i) advanceSearch(j.s[i], j.w2, j.s[i].blocks);
        finishJob();
    } else {
        j.perSample = (total + kHop - 16) / (kHop - 8);  // done well before the next hop
    }
}

// ---- transients -------------------------------------------------------------

// Feeds the pulse tracker and, when it is firmly locked, notices a predicted beat that passed with no onset.
void Engine::followPulse(float strength)
{
    if (pulseAmt_ <= 0.f) {
        if (pulse_.locked() || pulse_.confidence() > 0.f) { pulse_.reset(); flux_meter_.reset(); }
        pulseGrip_.store(0.f, std::memory_order_relaxed);
        return;
    }
    // A spectral frame reports an onset about half a window late; stamp it when the onset really happened.
    pulse_.push(strength, now_ - kFluxLag);
    pulseGrip_.store(pulse_.grip(), std::memory_order_relaxed);
    if (!pulse_.locked()) {
        beatCheckAt_ = -1;
        return;
    }
    const double off = pulse_.offsetToBeat(now_);
    if (prevOff_ > 0.0 && off <= 0.0) {
        beatAt_ = now_;
        beatCheckAt_ = static_cast<std::int64_t>(now_) + 384;  // 8 ms: time enough for an onset to be seen
    }
    prevOff_ = off;
    if (beatCheckAt_ >= 0 && static_cast<std::int64_t>(now_) >= beatCheckAt_) {
        beatCheckAt_ = -1;
        const double win = std::max(720.0, 0.12 * pulse_.periodSamples());
        if (pulse_.grip() * pulseAmt_ > 0.3f && double(lastOnset_) < double(beatAt_) - win) forceDecide_ = true;
    }
}

void Engine::detectOnset(float x)
{
    blockAcc_ += x * x;
    if (++blockCount_ < kBlock) return;
    const float e = blockAcc_ / kBlock;
    blockAcc_ = 0.f;
    blockCount_ = 0;
    float avg = 0.f;
    for (float h : history_) avg += h;
    avg *= 1.0f / kHistory;
    history_[historyAt_] = e;
    historyAt_ = (historyAt_ + 1) % kHistory;
    // One spectral frame every 4 ms (one tracker bin).
    float fluxStrength = 0.f;
    if (pulseAmt_ > 0.f && now_ >= FluxMeter::kWindow && ++fluxSince_ >= 4) {
        fluxSince_ = 0;
        for (int i = 0; i < FluxMeter::kWindow; ++i) fluxWin_[i] = ring_[(now_ - FluxMeter::kWindow + i) & (kRingSize - 1)];
        fluxStrength = flux_meter_.process(fluxWin_);
    }
    followPulse(fluxStrength);
    // On a locked pulse the threshold drops around the predicted beat and rises a little away from it.
    float ratio = kOnsetRatio;
    const float grip = pulse_.grip() * pulseAmt_;
    if (grip > 0.f) {
        const double win = std::max(720.0, 0.12 * pulse_.periodSamples());
        ratio *= std::fabs(pulse_.offsetToBeat(now_)) <= win ? 1.f - 0.7f * grip : 1.f + 0.4f * grip;
    }
    if (pendingAt_ < 0 && now_ >= kAttackSpan && e > ratio * avg + kOnsetFloor &&
        now_ - lastOnset_ >= kOnsetRefractory) {
        if (grip > 0.f) pulse_.nudge(now_);
        // The attack began up to one block ago; the span to match starts 1 ms before that.
        pendingAt_ = static_cast<std::int64_t>(now_) + kAttackSpan - kBlock - kAttackLead;
        lastOnset_ = now_;
    }
}

void Engine::onsetMatch()
{
    const Bank* bank = chooseBank(true);
    if (!bank) return;
    for (int i = 0; i < kAttackSpan; ++i) span_[i] = ring_[(now_ - kAttackSpan + i) & (kRingSize - 1)];
    float d[kAttackFeatureCount];
    attack_.extract(span_.data(), d);
    if (d[kAtkLoudness] < kGateDb) return;

    MatchParams p;
    for (int c = 0; c < kNumControls; ++c) p.v[c] = controls_[c].load(std::memory_order_relaxed);
    freshness_ = p.get(Freshness);
    const float w[kAttackFeatureCount] = {p.get(Loudness), p.get(Tone), p.get(Brightness), p.get(Brightness)};
    float zq[kAttackFeatureCount];
    for (int f = 0; f < kAttackFeatureCount; ++f) zq[f] = (d[f] - bank->onsetMean[f]) / bank->onsetStd[f];

    Cand top[kKeep];
    int n = 0;
    const std::size_t m = bank->onsetUnits.size();
    for (std::size_t i = 0; i < m; ++i) {
        float s = 0.f;
        for (int f = 0; f < kAttackFeatureCount; ++f) {
            const float diff = bank->onsetZ[i * kAttackFeatureCount + f] - zq[f];
            s += w[f] * w[f] * diff * diff;
        }
        if (n == kKeep && s >= top[kKeep - 1].cost) continue;
        int pos = n < kKeep ? n++ : kKeep - 1;
        while (pos > 0 && top[pos - 1].cost > s) {
            top[pos] = top[pos - 1];
            --pos;
        }
        top[pos] = {s, static_cast<std::uint32_t>(i)};
    }
    if (n == 0) return;
    const Cand c = top[pickCandidate(top, n, bank, p.candidates(), bank->onsetUnits.data())];
    const std::uint32_t unit = bank->onsetUnits[c.unit];
    const float gain = dbToGain(d[kAtkLoudness] - bank->onsetRaw[std::size_t(c.unit) * kAttackFeatureCount]);

    cancelJob();
    choke();
    // Onset grains are shorter the more Adapt is up: their flat top would otherwise last half the grain.
    const int steps = std::max(1, static_cast<int>(lengthMax_ - adapt_ * (lengthMax_ - 1) + 0.5f));
    spawn(bank, unit, gain, true, steps, true);
    setCur(bank, unit);
    curSteps_ = steps;
    hopTarget_ = steps * kHop;
    flux_ = kFluxHigh;  // a transient is the opposite of steady; grains stay short until things settle
    hold_ = std::max(1, kOnsetHold / steps);  // about 1000 samples of natural continuation
    sinceHop_ = 0;  // regular grains continue from the onset, one hop at a time
    remember(bank, unit);
}

// ---- audio entry points -----------------------------------------------------

void Engine::processStereo(const float* inL, const float* inR, float* outL, float* outR, int n)
{
    stereo_ = true;
    refreshLength();
    constexpr float kLevelSmooth = 1.0f / 960.f;  // about 20 ms
    cycles_.fetch_add(1);
    adoptMail();
    for (int i = 0; i < n; ++i) {
        levelL_ += kLevelSmooth * (inL[i] * inL[i] - levelL_);
        levelR_ += kLevelSmooth * (inR[i] * inR[i] - levelR_);
        step(0.5f * (inL[i] + inR[i]), outL[i], outR[i]);
    }
}

void Engine::process(const float* in, float* out, int n)
{
    stereo_ = false;
    refreshLength();
    cycles_.fetch_add(1);
    adoptMail();
    float unused;
    for (int i = 0; i < n; ++i) step(in[i], out[i], unused);
}

void Engine::refreshLength()
{
    lengthMax_ = std::max(1, std::min(8, static_cast<int>(controls_[Length].load(std::memory_order_relaxed) + 0.5f)));
    adapt_ = controls_[Adapt].load(std::memory_order_relaxed);
    pulseAmt_ = controls_[Pulse].load(std::memory_order_relaxed);
}

int Engine::planFromSteadiness() const
{
    const float s = static_cast<float>(lengthMax_) - adapt_ * static_cast<float>(lengthMax_ - 1) * (1.f - steady_);
    int n = std::max(1, std::min(lengthMax_, static_cast<int>(s + 0.5f)));
    // Locked on a pulse: the next decision should land on the next beat, so no grain hops over it.
    if (pulseAmt_ > 0.f && pulse_.grip() * pulseAmt_ > 0.15f) {
        const double ds = pulse_.untilNextBeat(now_);
        n = std::min(n, std::max(1, static_cast<int>(ds / kHop)));
    }
    return n;
}

// Every kHop samples: how much did the sound change since the last time? Changes are followed at once
// and forgotten over a few steps, so a brief wobble does not make the grains long again immediately.
void Engine::track()
{
    const Bank* b = curBank_ ? curBank_ : (slot_[A] ? slot_[A] : slot_[B]);
    for (int i = 0; i < kGrain; ++i) win_[i] = ring_[(now_ - kGrain + i) & (kRingSize - 1)];
    extractor_.extract(win_.data(), tq_);
    if (!b || tq_[kFeatLoudness] < kGateDb) {
        haveTrack_ = false;
        flux_ = kFluxHigh;
    } else {
        if (haveTrack_) {
            float d2 = 0.f;
            for (int i = 0; i <= kFeatFlatness; ++i) {  // timbre, loudness, centroid, flatness; zero crossings jitter too much
                const float d = (tq_[i] - prevTq_[i]) / b->stddev[i];
                d2 += d * d;
            }
            const float d = std::sqrt(d2);
            flux_ = d > flux_ ? d : flux_ + 0.2f * (d - flux_);
        }
        std::memcpy(prevTq_, tq_, sizeof(tq_));
        haveTrack_ = true;
    }
    steady_ = std::max(0.f, std::min(1.f, (kFluxHigh - flux_) / (kFluxHigh - kFluxLow)));
}

void Engine::step(float x, float& outL, float& outR)
{
    ring_[now_ & (kRingSize - 1)] = x;
    ++now_;
    detectOnset(x);
    if (pendingAt_ >= 0 && static_cast<std::int64_t>(now_) == pendingAt_) {
        pendingAt_ = -1;
        onsetMatch();
    }
    bool due = ++sinceHop_ >= hopTarget_;
    if (forceDecide_) {
        forceDecide_ = false;
        due = true;
    }
    if (++trackSince_ >= kHop && now_ >= static_cast<std::uint64_t>(kGrain)) {
        trackSince_ = 0;
        track();
        // The sound changed under a long grain: decide again now rather than at the end of its hop.
        due |= sinceHop_ >= kHop && sinceHop_ >= planFromSteadiness() * kHop;
    }
    if (due && now_ >= static_cast<std::uint64_t>(kGrain)) {
        sinceHop_ = 0;
        hop();
    } else if (job_.active) {
        advanceJob();
    }
    renderSample(outL, outR);
    if (!stereo_) outR = outL;
    limit(outL, outR);
}

void Engine::limit(float& l, float& r)
{
    const int p = limPos_;
    limDelayL_[p] = l;
    limDelayR_[p] = r;
    const float peak = std::max(std::fabs(l), std::fabs(r));
    limNeed_[p] = peak > kCeiling ? kCeiling / peak : 1.f;

    float m = 1.f;
    for (int i = 0; i < kLook; ++i) m = std::min(m, limNeed_[i]);  // ring order does not matter for a minimum
    limSum_ += static_cast<double>(m) - static_cast<double>(limMin_[p]);
    limMin_[p] = m;

    const float smooth = static_cast<float>(limSum_ / kLook);
    constexpr float kRelease = 1.0f / 2400.f;  // 0 to 1 in about 50 ms
    limGain_ = smooth < limGain_ ? smooth : std::min(smooth, limGain_ + kRelease);

    const int d = (p + 1) % kLook;  // oldest sample: the one the window was built to protect
    l = std::max(-kCeiling, std::min(kCeiling, limDelayL_[d] * limGain_));
    r = std::max(-kCeiling, std::min(kCeiling, limDelayR_[d] * limGain_));
    limPos_ = d;
}

void Engine::resetLimiter()
{
    limDelayL_.fill(0.f);
    limDelayR_.fill(0.f);
    limNeed_.fill(1.f);
    limMin_.fill(1.f);
    limPos_ = 0;
    limSum_ = kLook;
    limGain_ = 1.f;
}

void Engine::reset()
{
    cancelJob();
    clearCur();
    releaseAll();
    resetLimiter();
    std::fill(ring_.begin(), ring_.end(), 0.f);
    now_ = 0;
    sinceHop_ = 0;
    refreshLength();
    planSteps_ = curSteps_ = 1;
    hopTarget_ = kHop;
    curShift_ = 0;
    trackSince_ = 0;
    haveTrack_ = false;
    flux_ = kFluxHigh;
    steady_ = 0.f;
    hold_ = 0;
    for (int i = 0; i < kRecent; ++i) { recentBank_[i] = nullptr; recentUnit_[i] = 0; }
    levelL_ = levelR_ = scatter_ = 0.f;
    blockAcc_ = 0.f;
    blockCount_ = 0;
    std::fill(std::begin(history_), std::end(history_), 0.f);
    lastOnset_ = 0;
    pendingAt_ = -1;
    pulse_.reset();
    flux_meter_.reset();
    fluxSince_ = 0;
    pulseGrip_.store(0.f, std::memory_order_relaxed);
    forceDecide_ = false;
    prevOff_ = 0.0;
    beatCheckAt_ = -1;
}

}  // namespace replacer
