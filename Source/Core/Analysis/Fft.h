// Small in-place radix-2 complex FFT (no dependencies). Internal to Core/Analysis.
#pragma once
#include <cmath>
#include <cstddef>
#include <utility>
#include <vector>

namespace vm::analysis
{
class Fft
{
public:
    /** size must be a power of two >= 2. */
    explicit Fft (std::size_t size) : n (size), rev (size), cosT (size / 2), sinT (size / 2)
    {
        std::size_t bits = 0;
        while ((std::size_t (1) << bits) < n) ++bits;
        for (std::size_t i = 0; i < n; ++i)
        {
            std::size_t r = 0;
            for (std::size_t b = 0; b < bits; ++b)
                if (i & (std::size_t (1) << b)) r |= std::size_t (1) << (bits - 1 - b);
            rev[i] = r;
        }
        const double step = 2.0 * 3.14159265358979323846 / double (n);
        for (std::size_t k = 0; k < n / 2; ++k)
        {
            cosT[k] = std::cos (step * double (k));
            sinT[k] = std::sin (step * double (k));
        }
    }

    std::size_t size() const { return n; }

    /** Forward transform, unnormalised. re and im must hold size() values. */
    void forward (double* re, double* im) const
    {
        for (std::size_t i = 0; i < n; ++i)
            if (i < rev[i])
            {
                std::swap (re[i], re[rev[i]]);
                std::swap (im[i], im[rev[i]]);
            }
        for (std::size_t len = 2; len <= n; len <<= 1)
        {
            const std::size_t half = len / 2, step = n / len;
            for (std::size_t i = 0; i < n; i += len)
                for (std::size_t k = 0; k < half; ++k)
                {
                    const double wr = cosT[k * step], wi = -sinT[k * step];
                    const std::size_t a = i + k, b = a + half;
                    const double vr = re[b] * wr - im[b] * wi;
                    const double vi = re[b] * wi + im[b] * wr;
                    re[b] = re[a] - vr;
                    im[b] = im[a] - vi;
                    re[a] += vr;
                    im[a] += vi;
                }
        }
    }

    static std::size_t nextPow2 (std::size_t v)
    {
        std::size_t p = 2;
        while (p < v) p <<= 1;
        return p;
    }

private:
    std::size_t n;
    std::vector<std::size_t> rev;
    std::vector<double> cosT, sinT;
};
} // namespace vm::analysis
