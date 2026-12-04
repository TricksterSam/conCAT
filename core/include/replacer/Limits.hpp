#pragma once
#include <cstdint>

namespace replacer {

// Per-bank caps. Whichever is reached first applies.
struct Limits {
    double maxSeconds = 3.0 * 3600.0;
    std::uint32_t maxFiles = 5000;
    std::uint64_t maxCacheBytes = 1500ull * 1000 * 1000;  // 1.5 GB per bank
};

constexpr double kCacheRate = 48000.0;
constexpr int kCacheBytesPerSample = 2;  // mono int16 playback cache

inline std::uint64_t cacheBytesFor(double seconds)
{
    return static_cast<std::uint64_t>(seconds * kCacheRate * kCacheBytesPerSample);
}

// Soft limit for memory across resident banks (A and B slots).
constexpr std::uint64_t kTotalCacheBytes = 3000ull * 1000 * 1000;

}  // namespace replacer
