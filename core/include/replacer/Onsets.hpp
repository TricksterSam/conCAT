#pragma once
#include <cstddef>
#include <memory>
#include <vector>

namespace replacer {

// Offline onset detection for 48 kHz mono audio. Spectral flux on a log-mel
// spectrogram finds events; each is then refined in the time domain to the
// sample where the attack begins, so the grain starting there contains the
// whole transient.
class OnsetDetector {
public:
    OnsetDetector();
    ~OnsetDetector();
    OnsetDetector(const OnsetDetector&) = delete;
    OnsetDetector& operator=(const OnsetDetector&) = delete;

    // Peak-picking threshold on the normalized flux. Lower finds more onsets.
    void setThreshold(float delta) { delta_ = delta; }

    // Sorted sample positions, at least 256 samples apart.
    std::vector<std::size_t> detect(const float* x, std::size_t n);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    float delta_ = 0.07f;
};

// True if the signal is already at a significant level in its first 10 ms
// (a one-shot sample whose attack is at sample 0).
bool beginsWithAttack(const float* x, std::size_t n);

}  // namespace replacer
