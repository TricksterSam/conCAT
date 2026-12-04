#include "replacer/BankSet.hpp"

namespace replacer {

int BankSet::select(int bank)
{
    if (bank < 0 || bank >= kNumBanks) return -1;
    if (slot_[A] == bank) return A;
    if (slot_[B] == bank) return B;
    const int s = next_;
    slot_[s] = bank;
    next_ = s == A ? B : A;
    return s;
}

void BankSet::restore(int a, int b, int next)
{
    auto ok = [](int x) { return x >= 0 && x < kNumBanks ? x : kEmpty; };
    slot_[A] = ok(a);
    slot_[B] = ok(b);
    next_ = next == B ? B : A;
}

BankSet::Slot BankSet::pick(float crossfade, float u) const
{
    if (!hasB()) return A;
    return u < crossfade ? B : A;
}

}  // namespace replacer
