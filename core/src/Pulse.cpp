#include "replacer/Pulse.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "pffft.h"

namespace replacer {

namespace {
constexpr int kLagsPerBin = 8;
constexpr int kEvalEveryBins = 64;  // about 4 evaluations a second
}  // namespace

FluxMeter::FluxMeter()
{
    setup_ = pffft_new_setup(kWindow, PFFFT_REAL);
    in_ = static_cast<float*>(pffft_aligned_malloc(sizeof(float) * kWindow));
    out_ = static_cast<float*>(pffft_aligned_malloc(sizeof(float) * kWindow));
    work_ = static_cast<float*>(pffft_aligned_malloc(sizeof(float) * kWindow));
    for (int i = 0; i < kWindow; ++i) hann_[i] = static_cast<float>(0.5 - 0.5 * std::cos(6.283185307179586 * i / kWindow));
    reset();
}

FluxMeter::~FluxMeter()
{
    pffft_aligned_free(in_);
    pffft_aligned_free(out_);
    pffft_aligned_free(work_);
    pffft_destroy_setup(static_cast<PFFFT_Setup*>(setup_));
}

void FluxMeter::reset()
{
    prev_.fill(0.f);
    base_ = peak_ = 0.f;
    havePrev_ = false;
}

float FluxMeter::process(const float* window)
{
    for (int i = 0; i < kWindow; ++i) in_[i] = window[i] * hann_[i];
    pffft_transform_ordered(static_cast<PFFFT_Setup*>(setup_), in_, out_, work_, PFFFT_FORWARD);
    float flux = 0.f;
    for (int k = 1; k < kWindow / 2; ++k) {  // ordered real output: re, im pairs (bin 0 and Nyquist share the first pair)
        const float re = out_[2 * k], im = out_[2 * k + 1];
        const float m = std::log1p(50.f * std::sqrt(re * re + im * im));
        if (havePrev_) flux += std::max(0.f, m - prev_[k]);
        prev_[k] = m;
    }
    if (!havePrev_) {
        havePrev_ = true;
        return 0.f;
    }
    // Frames come every 4 ms. Rise above the average of the last ~0.5 s, in units of the strongest recent rise (which forgets over ~10 s).
    const float rise = std::max(0.f, flux - base_);
    base_ += 0.008f * (flux - base_);
    peak_ = std::max(rise, peak_ * 0.9996f);
    return std::min(4.f, 2.f * rise / (0.7f * peak_ + 1e-6f));
}

void PulseTracker::reset()
{
    x_.fill(0.f);
    r_.fill(0.f);
    at_ = binCount_ = filled_ = 0;
    binMax_ = carry_ = 0.f;
    lagDone_ = kMaxLag + 1;
    sinceEval_ = above_ = below_ = 0;
    locked_ = haveBeat_ = false;
    conf_ = grip_ = 0.f;
    period_ = lastBeat_ = 0.0;
}

double PulseTracker::offsetToBeat(std::uint64_t now) const
{
    if (!haveBeat_ || period_ <= 0.0) return 0.0;
    double d = std::fmod(double(now) - lastBeat_, period_);
    if (d < 0) d += period_;
    return d > period_ * 0.5 ? period_ - d : -d;  // positive: the beat is still ahead
}

double PulseTracker::untilNextBeat(std::uint64_t now) const
{
    if (!haveBeat_ || period_ <= 0.0) return 0.0;
    double d = std::fmod(double(now) - lastBeat_, period_);
    if (d < 0) d += period_;
    return period_ - d;
}

void PulseTracker::nudge(std::uint64_t now)
{
    if (!locked_ || !haveBeat_) return;
    const double off = offsetToBeat(now);  // beat - now
    if (std::fabs(off) < std::max(0.12 * period_, 720.0)) lastBeat_ -= 0.25 * off;
}

void PulseTracker::push(float strength, std::uint64_t now)
{
    binMax_ = std::max(binMax_, strength);
    if (++binCount_ < kBinSamples / 48) return;
    binCount_ = 0;
    // Each spike is spread over its neighbours (1/4, 1/2, 1/4) so a pulse that falls between bins still lines up with itself.
    x_[at_] = carry_ + 0.5f * binMax_;
    x_[(at_ + kBins - 1) % kBins] += 0.25f * binMax_;
    carry_ = 0.25f * binMax_;
    binMax_ = 0.f;
    at_ = (at_ + 1) % kBins;
    filled_ = std::min(filled_ + 1, kBins);
    ++sinceEval_;

    if (filled_ < kBins / 2) return;
    if (lagDone_ > kMaxLag && sinceEval_ >= kEvalEveryBins) {
        // Start a new pass: mean and variance of the history first.
        float s = 0.f, s2 = 0.f;
        for (int i = 0; i < kBins; ++i) { s += x_[i]; s2 += x_[i] * x_[i]; }
        mean_ = s / kBins;
        var_ = s2 / kBins - mean_ * mean_;
        lagDone_ = kMinLag;
        sinceEval_ = 0;
    }
    if (lagDone_ <= kMaxLag) {
        const int n = filled_;
        for (int k = 0; k < kLagsPerBin && lagDone_ <= kMaxLag; ++k, ++lagDone_) {
            const int lag = lagDone_;
            float acc = 0.f;
            for (int i = lag; i < n; ++i) {
                const float a = x_[(at_ - 1 - i + kBins * 2) % kBins] - mean_;
                const float b = x_[(at_ - 1 - i + lag + kBins * 2) % kBins] - mean_;
                acc += a * b;
            }
            r_[lag] = var_ > 1e-9f ? acc / ((n - lag) * var_) : 0.f;
        }
        if (lagDone_ > kMaxLag) evaluate(now);
    }
}

void PulseTracker::evaluate(std::uint64_t now)
{
    // Strongest peak first, then the shortest peak that is nearly as strong (a subdivision), unless it is not a clean fraction.
    int best = 0;
    for (int l = kMinLag + 1; l < kMaxLag; ++l)
        if (r_[l] > r_[l - 1] && r_[l] >= r_[l + 1] && (best == 0 || r_[l] > r_[best])) best = l;
    if (best == 0) {
        conf_ *= 0.5f;
    } else {
        int pick = best;
        for (int l = kMinLag + 1; l < best; ++l) {
            if (!(r_[l] > r_[l - 1] && r_[l] >= r_[l + 1]) || r_[l] < 0.8f * r_[best]) continue;
            const double k = double(best) / l;
            if (std::fabs(k - std::round(k)) < 0.06 * k && std::round(k) >= 2.0) { pick = l; break; }
        }
        // Stay on the period already followed while it is still nearly as strong.
        if (haveBeat_ && period_ > 0.0) {
            const int cur = static_cast<int>(period_ / kBinSamples + 0.5);
            for (int l = std::max(kMinLag + 1, cur - 2); l <= std::min(kMaxLag - 1, cur + 2); ++l)
                if (r_[l] > r_[l - 1] && r_[l] >= r_[l + 1] && r_[l] >= 0.85f * r_[pick]) { pick = l; break; }
        }
        const float a = r_[pick - 1], b = r_[pick], c = r_[pick + 1];
        const float den = a - 2.f * b + c;
        const float frac = std::fabs(den) > 1e-9f ? std::max(-0.5f, std::min(0.5f, 0.5f * (a - c) / den)) : 0.f;
        const double p = (pick + frac) * kBinSamples;
        const float cf = r_[pick];
        conf_ += 0.6f * (cf - conf_);

        if (cf >= kLockOn) { ++above_; below_ = 0; }
        else if (cf < kLockOff) { ++below_; above_ = 0; }
        else { above_ = below_ = 0; }
        if (!locked_ && above_ >= 2) locked_ = true;
        if (locked_ && below_ >= 3) locked_ = false;

        if (locked_ || above_ > 0) {
            period_ = period_ > 0.0 && locked_ ? period_ + 0.5 * (p - period_) : p;
            // Phase: the offset whose comb of past beats collects the most onset strength.
            const int lag = static_cast<int>(period_ / kBinSamples + 0.5);
            float bestScore = -1.f;
            int bestPhi = 0;
            const int beats = std::min(8, filled_ / std::max(1, lag) - 1);
            for (int phi = 0; phi < lag; ++phi) {
                float sc = 0.f;
                for (int k = 0; k <= beats; ++k) {
                    const int idx = phi + int(std::lround(k * period_ / kBinSamples));
                    if (idx >= filled_) break;
                    sc += x_[(at_ - 1 - idx + kBins * 2) % kBins];
                }
                if (sc > bestScore) { bestScore = sc; bestPhi = phi; }
            }
            const double beatT = double(now) - double(bestPhi) * kBinSamples;
            if (!haveBeat_ || !locked_) {
                lastBeat_ = beatT;
            } else {
                double d = std::fmod(beatT - lastBeat_, period_);
                if (d > period_ * 0.5) d -= period_;
                if (d < -period_ * 0.5) d += period_;
                lastBeat_ += 0.3 * d;
            }
            haveBeat_ = true;
        }
    }
    const float g = (conf_ - kLockOff) / (kLockOn + 0.25f - kLockOff);
    grip_ = locked_ ? std::max(0.f, std::min(1.f, g)) : 0.f;
    if (!locked_ && conf_ < kLockOff) haveBeat_ = false;
}

}  // namespace replacer
