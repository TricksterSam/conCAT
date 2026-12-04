#pragma once
#include <cstddef>
#include <vector>

namespace replacer {

// Windowed-sinc (Kaiser) resampler for offline use; allocates. Output length is
// floor(n * dstRate / srcRate). Equal rates return a copy.
std::vector<float> resample(const float* in, std::size_t n, double srcRate, double dstRate);

}  // namespace replacer
