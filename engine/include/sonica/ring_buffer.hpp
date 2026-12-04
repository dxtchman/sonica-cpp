// A lock-free single-producer single-consumer ring of floats: the decoding thread writes, the sound card's
// thread reads, and neither ever waits for the other (the audio thread must never block).
#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstring>
#include <vector>

namespace sonica {

class FloatRing {
public:
    explicit FloatRing(size_t capacity) : buf_(capacity + 1) {}

    size_t capacity() const { return buf_.size() - 1; }
    size_t readable() const {
        const size_t w = write_.load(std::memory_order_acquire);
        const size_t r = read_.load(std::memory_order_relaxed);
        return w >= r ? w - r : w + buf_.size() - r;
    }
    size_t writable() const { return capacity() - readable(); }

    /** Producer: writes up to n samples, returns how many fit. */
    size_t write(const float* src, size_t n) {
        const size_t w = write_.load(std::memory_order_relaxed);
        const size_t r = read_.load(std::memory_order_acquire);
        const size_t size = buf_.size();
        const size_t free = (r > w ? r - w : r + size - w) - 1;
        n = std::min(n, free);
        const size_t first = std::min(n, size - w);
        std::memcpy(buf_.data() + w, src, first * sizeof(float));
        std::memcpy(buf_.data(), src + first, (n - first) * sizeof(float));
        write_.store((w + n) % size, std::memory_order_release);
        return n;
    }

    /** Consumer: reads up to n samples, returns how many there were. */
    size_t read(float* dst, size_t n) {
        if (clearRequested_.load(std::memory_order_acquire)) {
            clearRequested_.store(false, std::memory_order_relaxed);
            clear();
        }
        const size_t r = read_.load(std::memory_order_relaxed);
        const size_t w = write_.load(std::memory_order_acquire);
        const size_t size = buf_.size();
        const size_t avail = w >= r ? w - r : w + size - r;
        n = std::min(n, avail);
        const size_t first = std::min(n, size - r);
        std::memcpy(dst, buf_.data() + r, first * sizeof(float));
        std::memcpy(dst + first, buf_.data(), (n - first) * sizeof(float));
        read_.store((r + n) % size, std::memory_order_release);
        return n;
    }

    /** Consumer thread only (or with both sides stopped): forget everything. */
    void clear() { read_.store(write_.load(std::memory_order_acquire), std::memory_order_release); }
    /** Any thread (a seek): the reader drops everything written so far at its next read. */
    void requestClear() { clearRequested_.store(true, std::memory_order_release); }

private:
    std::vector<float> buf_;
    std::atomic<size_t> write_{0};
    std::atomic<size_t> read_{0};
    std::atomic<bool> clearRequested_{false};
};

} // namespace sonica
