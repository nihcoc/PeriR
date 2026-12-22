// SPDX-License-Identifier: LicenseRef-PeriR-NonCommercial-1.0
#include "fft.hpp"

#include <cmath>
#include <stdexcept>
#include <utility>

namespace perir::dsp {

Fft::Fft(std::size_t n) : n_(n)
{
    if (!isPowerOfTwo(n))
        throw std::invalid_argument("FFT size must be a power of two");
    std::size_t bits = 0;
    while ((std::size_t(1) << bits) < n)
        ++bits;
    bitrev_.resize(n);
    for (std::size_t i = 0; i < n; ++i) {
        std::size_t r = 0;
        for (std::size_t b = 0; b < bits; ++b)
            if (i & (std::size_t(1) << b))
                r |= std::size_t(1) << (bits - 1 - b);
        bitrev_[i] = r;
    }
    twiddle_.resize(n / 2);
    // twiddles in double, then rounded once, so large sizes keep their accuracy
    const double step = -2.0 * M_PI / double(n);
    for (std::size_t k = 0; k < n / 2; ++k)
        twiddle_[k] = std::complex<float>(float(std::cos(step * double(k))), float(std::sin(step * double(k))));
}

void Fft::forward(std::complex<float> *x) const
{
    for (std::size_t i = 0; i < n_; ++i)
        if (i < bitrev_[i])
            std::swap(x[i], x[bitrev_[i]]);
    for (std::size_t len = 2; len <= n_; len <<= 1) {
        const std::size_t half = len / 2;
        const std::size_t tstep = n_ / len;
        for (std::size_t base = 0; base < n_; base += len) {
            for (std::size_t j = 0; j < half; ++j) {
                const std::complex<float> w = twiddle_[j * tstep];
                const std::complex<float> a = x[base + j];
                const std::complex<float> b = x[base + j + half] * w;
                x[base + j] = a + b;
                x[base + j + half] = a - b;
            }
        }
    }
}

} // namespace perir::dsp
