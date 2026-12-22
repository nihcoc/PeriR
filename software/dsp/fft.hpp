// SPDX-License-Identifier: LicenseRef-PeriR-NonCommercial-1.0
// PeriR's own radix-2 FFT (iterative, decimation in time, in place). No external DSP library.
#ifndef PERIR_DSP_FFT_HPP
#define PERIR_DSP_FFT_HPP

#include <complex>
#include <cstddef>
#include <vector>

namespace perir::dsp {

class Fft {
public:
    // n must be a power of two (>= 2); throws std::invalid_argument otherwise
    explicit Fft(std::size_t n);

    std::size_t size() const { return n_; }

    // forward transform of n samples in place, X[k] = sum x[t] e^(-j 2 pi k t / n), unscaled
    void forward(std::complex<float> *data) const;

    static bool isPowerOfTwo(std::size_t n) { return n >= 2 && (n & (n - 1)) == 0; }

private:
    std::size_t n_;
    std::vector<std::size_t> bitrev_;          // swap partner of each index
    std::vector<std::complex<float>> twiddle_;  // e^(-j 2 pi k / n), k < n/2
};

} // namespace perir::dsp

#endif
