#pragma once
#include <array>

namespace replacer {

constexpr int kNumBanks = 8;

// Pure slot logic for the two crossfade slots. No audio data lives here.
// Selections alternate A, B, A, B... Re-selecting a bank already in a slot
// changes nothing.
class BankSet {
public:
    enum Slot { A = 0, B = 1 };
    static constexpr int kEmpty = -1;

    // Returns the slot the bank now occupies, or -1 for an invalid bank.
    int select(int bank);

    int bankInSlot(Slot s) const { return slot_[s]; }
    bool hasB() const { return slot_[B] != kEmpty; }
    Slot nextSlot() const { return static_cast<Slot>(next_); }

    // Restores a saved state (patch recall). Invalid banks become empty.
    void restore(int a, int b, int next);

    // Picks the slot for a new match: u in [0,1) is a uniform random draw and
    // crossfade in [0,1] is the probability of choosing B. Empty B always yields A.
    Slot pick(float crossfade, float u) const;

private:
    std::array<int, 2> slot_{kEmpty, kEmpty};
    int next_ = A;
};

}  // namespace replacer
