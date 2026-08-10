#pragma once
#include <vector>
#include <memory>
#include <atomic>
#include "types.hpp"
#include "order_book.hpp"
#include "order_node_pool.hpp"
#include "spsc_queue.hpp"

constexpr std::size_t kInboundQueueCapacity = 1u << 16;  // per-producer, must be power of 2
constexpr std::size_t kOutboundQueueCapacity = 1u << 18; // trades tend to fan out, give it room

using InboundQueue  = SPSCQueue<InboundMessage, kInboundQueueCapacity>;
using OutboundQueue = SPSCQueue<Trade, kOutboundQueueCapacity>;

// Runs on exactly one dedicated thread. Owns one OrderBook per symbol, so
// no locking is ever needed on book state — the single-writer thread *is*
// the synchronization mechanism. Drains N inbound SPSC queues (one per
// producer thread) round-robin, applies each message to the right symbol's
// book, and pushes resulting Trades onto a single outbound queue.
class MatchingEngine {
public:
    MatchingEngine(std::size_t num_symbols, std::size_t pool_capacity_per_symbol,
                   std::vector<InboundQueue*> input_queues, OutboundQueue& output_queue);

    // Runs until `producers_done` is set AND every input queue is empty.
    // `processed_count` is updated so main() can compute throughput without
    // touching engine-internal state from another thread.
    void run(const std::atomic<bool>& producers_done, std::atomic<uint64_t>& processed_count);

private:
    void dispatch(const InboundMessage& msg, std::vector<Trade>& scratch_trades);

    std::vector<std::unique_ptr<OrderNodePool>> pools_;
    std::vector<std::unique_ptr<OrderBook>> books_;
    std::vector<InboundQueue*> input_queues_;
    OutboundQueue& output_queue_;
};
