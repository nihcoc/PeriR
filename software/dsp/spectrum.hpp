// SPDX-License-Identifier: LicenseRef-PeriR-NonCommercial-1.0
// Power spectrum for the display: Hann window, FFT, exponential averaging of power, dBFS
// (a full-scale complex tone reads 0 dB), centred (DC in the middle) and reduced to a pixel width.
#ifndef PERIR_DSP_SPECTRUM_HPP
#define PERIR_DSP_SPECTRUM_HPP

#include "fft.hpp"

#include <complex>
#include <cstddef>
#include <vector>

namespace perir::dsp {

class Spectrum {
public:
    explicit Spectrum(std::size_t fftSize);

    std::size_t size() const { return fft_.size(); }

    // weight of a new frame in the running average, 0 < alpha <= 1 (1 = no averaging)
    void setAveraging(float alpha);
    float averaging() const { return alpha_; }

    // forget the average (after a retune or rate change)
    void reset();

    // one frame of size() samples (CF32, full scale 1.0)
    void process(const std::complex<float> *in);

    // averaged power in dBFS, size() bins, bin 0 = -fs/2, bin size()/2 = DC
    void powerDb(std::vector<float> &out) const;

    // reduce bins to `width` columns; each column takes the maximum of the bins it covers
    // (narrow carriers stay visible), or interpolates when there are fewer bins than columns
    static void reduce(const std::vector<float> &db, std::size_t width, std::vector<float> &out);

private:
    Fft fft_;
    std::vector<float> window_;
    std::vector<std::complex<float>> work_;
    std::vector<float> avg_;   // linear power, natural FFT order
    float alpha_ = 0.3f;
    float norm_ = 1.0f;        // 1 / (sum of window)^2
    bool primed_ = false;
};

} // namespace perir::dsp

#endif
