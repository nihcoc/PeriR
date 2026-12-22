// SPDX-License-Identifier: LicenseRef-PeriR-NonCommercial-1.0
// Single-producer single-consumer lock-free sample ring. The RX thread writes, the spectrum
// worker reads; when the ring is full the writer drops the new samples and counts them, so the
// reader (and the UI behind it) never holds up the stream.
#ifndef PERIR_CORE_RING_HPP
#define PERIR_CORE_RING_HPP

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace perir::core {

template <typename T>
class SpscRing {
public:
    // capacity is rounded up to a power of two
    explicit SpscRing(std::size_t capacity)
    {
        std::size_t c = 2;
        while (c < capacity)
            c <<= 1;
        buf_.resize(c);
        mask_ = c - 1;
    }

    std::size_t capacity() const { return buf_.size(); }

    // producer: copies up to n items, returns how many fit
    std::size_t push(const T *src, std::size_t n)
    {
        const std::size_t w = write_.load(std::memory_order_relaxed);
        const std::size_t r = read_.load(std::memory_order_acquire);
        const std::size_t room = buf_.size() - (w - r);
        const std::size_t take = std::min(n, room);
        for (std::size_t i = 0; i < take; ++i)
            buf_[(w + i) & mask_] = src[i];
        write_.store(w + take, std::memory_order_release);
        if (take < n)
            overruns_.fetch_add(n - take, std::memory_order_relaxed);
        return take;
    }

    // consumer
    std::size_t available() const
    {
        return write_.load(std::memory_order_acquire) - read_.load(std::memory_order_relaxed);
    }

    std::size_t pop(T *dst, std::size_t n)
    {
        const std::size_t r = read_.load(std::memory_order_relaxed);
        const std::size_t w = write_.load(std::memory_order_acquire);
        const std::size_t take = std::min(n, w - r);
        for (std::size_t i = 0; i < take; ++i)
            dst[i] = buf_[(r + i) & mask_];
        read_.store(r + take, std::memory_order_release);
        return take;
    }

    // consumer: drop items without copying (catch up with the stream)
    std::size_t skip(std::size_t n)
    {
        const std::size_t r = read_.load(std::memory_order_relaxed);
        const std::size_t w = write_.load(std::memory_order_acquire);
        const std::size_t take = std::min(n, w - r);
        read_.store(r + take, std::memory_order_release);
        return take;
    }

    // only while neither side runs
    void clear()
    {
        read_.store(0);
        write_.store(0);
        overruns_.store(0);
    }

    std::uint64_t overruns() const { return overruns_.load(std::memory_order_relaxed); }

private:
    std::vector<T> buf_;
    std::size_t mask_ = 0;
    alignas(64) std::atomic<std::size_t> write_{0};
    alignas(64) std::atomic<std::size_t> read_{0};
    std::atomic<std::uint64_t> overruns_{0};
};

} // namespace perir::core

#endif
