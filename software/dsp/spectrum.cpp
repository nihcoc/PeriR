// SPDX-License-Identifier: LicenseRef-PeriR-NonCommercial-1.0
#include "spectrum.hpp"

#include <algorithm>
#include <cmath>

namespace perir::dsp {

namespace {
constexpr float kFloorDb = -200.0f;
}

Spectrum::Spectrum(std::size_t fftSize) : fft_(fftSize), window_(fftSize), work_(fftSize), avg_(fftSize, 0.0f)
{
    // periodic Hann
    double sum = 0.0;
    for (std::size_t i = 0; i < fftSize; ++i) {
        window_[i] = float(0.5 - 0.5 * std::cos(2.0 * M_PI * double(i) / double(fftSize)));
        sum += window_[i];
    }
    norm_ = float(1.0 / (sum * sum));
}

void Spectrum::setAveraging(float alpha)
{
    alpha_ = std::clamp(alpha, 0.01f, 1.0f);
}

void Spectrum::reset()
{
    primed_ = false;
}

void Spectrum::process(const std::complex<float> *in)
{
    const std::size_t n = fft_.size();
    for (std::size_t i = 0; i < n; ++i)
        work_[i] = in[i] * window_[i];
    fft_.forward(work_.data());
    if (!primed_) {
        for (std::size_t i = 0; i < n; ++i)
            avg_[i] = std::norm(work_[i]) * norm_;
        primed_ = true;
        return;
    }
    const float a = alpha_, b = 1.0f - alpha_;
    for (std::size_t i = 0; i < n; ++i)
        avg_[i] = b * avg_[i] + a * std::norm(work_[i]) * norm_;
}

void Spectrum::powerDb(std::vector<float> &out) const
{
    const std::size_t n = fft_.size(), half = n / 2;
    out.resize(n);
    for (std::size_t i = 0; i < n; ++i) {
        const float p = avg_[(i + half) % n];   // fftshift
        out[i] = p > 0.0f ? std::max(10.0f * std::log10(p), kFloorDb) : kFloorDb;
    }
}

void Spectrum::reduce(const std::vector<float> &db, std::size_t width, std::vector<float> &out)
{
    out.assign(width, kFloorDb);
    const std::size_t n = db.size();
    if (!n || !width)
        return;
    if (n >= width) {
        for (std::size_t c = 0; c < width; ++c) {
            const std::size_t lo = c * n / width;
            const std::size_t hi = std::max(lo + 1, (c + 1) * n / width);
            out[c] = *std::max_element(db.begin() + std::ptrdiff_t(lo), db.begin() + std::ptrdiff_t(hi));
        }
    } else {
        for (std::size_t c = 0; c < width; ++c) {
            const double pos = (double(c) + 0.5) * double(n) / double(width) - 0.5;
            const double cl = std::clamp(pos, 0.0, double(n - 1));
            const std::size_t i0 = std::size_t(cl);
            const std::size_t i1 = std::min(i0 + 1, n - 1);
            const float f = float(cl - double(i0));
            out[c] = db[i0] * (1.0f - f) + db[i1] * f;
        }
    }
}

} // namespace perir::dsp
