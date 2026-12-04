#include "replacer/Resample.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numeric>

namespace replacer {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr int kZeroCrossings = 16;  // sinc lobes on each side at the cutoff
constexpr int kTableRes = 256;      // kernel table samples per unit of x
constexpr double kKaiserBeta = 9.0;
constexpr std::uint64_t kMaxPhases = 4096;  // above this, taps are computed per output sample

double bessel0(double x)
{
    double sum = 1.0, term = 1.0;
    for (int k = 1; k < 50; ++k) {
        term *= (x / (2.0 * k)) * (x / (2.0 * k));
        sum += term;
        if (term < 1e-12 * sum) break;
    }
    return sum;
}

// sinc(x) * Kaiser(x / kZeroCrossings), tabulated for x >= 0.
class Kernel {
public:
    Kernel() : t_(std::size_t(kZeroCrossings) * kTableRes + 2, 0.f)
    {
        const double norm = bessel0(kKaiserBeta);
        for (std::size_t k = 0; k <= std::size_t(kZeroCrossings) * kTableRes; ++k) {
            const double x = double(k) / kTableRes;
            const double u = x / kZeroCrossings;
            const double w = u >= 1.0 ? 0.0 : bessel0(kKaiserBeta * std::sqrt(1.0 - u * u)) / norm;
            const double s = x == 0.0 ? 1.0 : std::sin(kPi * x) / (kPi * x);
            t_[k] = static_cast<float>(s * w);
        }
    }
    float at(double ax) const
    {
        const double p = ax * kTableRes;
        const auto i = static_cast<std::size_t>(p);
        if (i + 1 >= t_.size()) return 0.f;
        const float frac = static_cast<float>(p - double(i));
        return t_[i] + (t_[i + 1] - t_[i]) * frac;
    }

private:
    std::vector<float> t_;
};

const Kernel& kernel()
{
    static const Kernel k;
    return k;
}

// Weights for taps i0-H+1 .. i0+H where the output sits `frac` after sample i0. Sum to 1.
void fillTaps(double frac, int H, double scale, float* w)
{
    const Kernel& k = kernel();
    double sum = 0.0;
    for (int j = 0; j < 2 * H; ++j) {
        const double d = double(j - H + 1) - frac;
        w[j] = k.at(std::abs(scale * d));
        sum += w[j];
    }
    const float inv = static_cast<float>(1.0 / sum);
    for (int j = 0; j < 2 * H; ++j) w[j] *= inv;
}

float dot(const float* a, const float* b, int n)
{
    float s0 = 0, s1 = 0, s2 = 0, s3 = 0;
    int i = 0;
    for (; i + 4 <= n; i += 4) {
        s0 += a[i] * b[i];
        s1 += a[i + 1] * b[i + 1];
        s2 += a[i + 2] * b[i + 2];
        s3 += a[i + 3] * b[i + 3];
    }
    for (; i < n; ++i) s0 += a[i] * b[i];
    return (s0 + s1) + (s2 + s3);
}

}  // namespace

std::vector<float> resample(const float* in, std::size_t n, double srcRate, double dstRate)
{
    if (n == 0 || srcRate <= 0 || dstRate <= 0) return {};
    if (srcRate == dstRate) return std::vector<float>(in, in + n);

    const double ratio = dstRate / srcRate;
    const double scale = std::min(1.0, ratio * 0.98);  // cutoff relative to the input Nyquist
    const int H = static_cast<int>(std::ceil(kZeroCrossings / scale));
    const std::size_t outN = static_cast<std::size_t>(std::floor(double(n) * ratio));

    // Zero padding keeps the inner loop free of bounds checks.
    std::vector<float> padded(n + 2 * std::size_t(H), 0.f);
    std::copy(in, in + n, padded.begin() + H);

    std::vector<float> out(outN);
    const double rs = std::round(srcRate), rd = std::round(dstRate);
    const bool integral = std::abs(rs - srcRate) < 1e-9 && std::abs(rd - dstRate) < 1e-9;

    if (integral) {
        const auto g = std::gcd(static_cast<std::uint64_t>(rs), static_cast<std::uint64_t>(rd));
        const std::uint64_t S = static_cast<std::uint64_t>(rs) / g, D = static_cast<std::uint64_t>(rd) / g;
        if (D <= kMaxPhases) {
            std::vector<float> taps(std::size_t(D) * 2 * H);
            for (std::uint64_t ph = 0; ph < D; ++ph) fillTaps(double(ph) / double(D), H, scale, &taps[ph * 2 * H]);
            for (std::size_t o = 0; o < outN; ++o) {
                const std::uint64_t pos = std::uint64_t(o) * S;
                const std::size_t i0 = static_cast<std::size_t>(pos / D);
                // padded index of input sample (i0 - H + 1) is i0 + 1
                out[o] = dot(&padded[i0 + 1], &taps[(pos % D) * 2 * H], 2 * H);
            }
            return out;
        }
    }

    std::vector<float> w(2 * std::size_t(H));
    const double step = srcRate / dstRate;
    for (std::size_t o = 0; o < outN; ++o) {
        const double t = double(o) * step;
        const double fl = std::floor(t);
        fillTaps(t - fl, H, scale, w.data());
        out[o] = dot(&padded[static_cast<std::size_t>(fl) + 1], w.data(), 2 * H);
    }
    return out;
}

}  // namespace replacer
