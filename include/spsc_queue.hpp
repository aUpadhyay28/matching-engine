#pragma once
#include <atomic>
#include <array>
#include <cstddef>
#include <cstdint>

// Single-Producer Single-Consumer bounded lock-free ring buffer.
// Wait-free push/pop under the single-producer/single-consumer contract.
// Capacity must be a power of two so index wrap can use a bitmask instead
// of a modulo (modulo on the hot path costs real cycles at high throughput).
template <typename T, std::size_t Capacity>
class SPSCQueue {
    static_assert((Capacity & (Capacity - 1)) == 0, "Capacity must be a power of two");
    static constexpr std::size_t kMask = Capacity - 1;

public:
    SPSCQueue() = default;
    SPSCQueue(const SPSCQueue&) = delete;
    SPSCQueue& operator=(const SPSCQueue&) = delete;

    // Producer side only.
    bool try_push(const T& item) {
        const std::size_t tail = tail_.load(std::memory_order_relaxed);
        const std::size_t next_tail = (tail + 1) & kMask;
        // Acquire: synchronizes with the consumer's release of head_ so we
        // see an up-to-date "is there space" answer.
        if (next_tail == head_.load(std::memory_order_acquire)) {
            return false; // full
        }
        buffer_[tail] = item;
        // Release: publishes the write above to the consumer.
        tail_.store(next_tail, std::memory_order_release);
        return true;
    }

    // Consumer side only.
    bool try_pop(T& out) {
        const std::size_t head = head_.load(std::memory_order_relaxed);
        if (head == tail_.load(std::memory_order_acquire)) {
            return false; // empty
        }
        out = buffer_[head];
        head_.store((head + 1) & kMask, std::memory_order_release);
        return true;
    }

    bool empty() const {
        return head_.load(std::memory_order_acquire) == tail_.load(std::memory_order_acquire);
    }

private:
    // Padding keeps head_/tail_ on separate cache lines so the producer
    // spinning on tail_ and the consumer spinning on head_ don't ping-pong
    // the same cache line back and forth between cores (false sharing).
    alignas(64) std::atomic<std::size_t> head_{0};
    alignas(64) std::atomic<std::size_t> tail_{0};
    alignas(64) std::array<T, Capacity> buffer_{};
};
