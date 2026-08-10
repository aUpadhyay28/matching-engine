#pragma once
#include <cstdint>
#include <chrono>

enum class Side : uint8_t { Buy = 0, Sell = 1 };
enum class MsgType : uint8_t { New = 0, Cancel = 1 };

// Inbound message from a producer (simulated client / feed).
// Prices are integer "ticks" (e.g. cents) — never use floating point for
// money in a matching engine: FP rounding can create phantom crosses.
struct InboundMessage {
    MsgType  type;
    uint64_t order_id;
    uint32_t symbol_id;
    Side     side;
    int64_t  price;      // ticks; ignored for Cancel
    uint32_t quantity;   // ignored for Cancel
    uint64_t t_enqueue_ns; // producer-side timestamp, for latency measurement
};

// Emitted by the engine whenever a resting order and an aggressing order cross.
struct Trade {
    uint64_t resting_order_id;
    uint64_t aggressing_order_id;
    uint32_t symbol_id;
    int64_t  price;
    uint32_t quantity;
    uint64_t t_enqueue_ns;  // timestamp of the aggressing order at ingress
    uint64_t t_matched_ns;  // timestamp when the match was produced
};

inline uint64_t now_ns() {
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count());
}
