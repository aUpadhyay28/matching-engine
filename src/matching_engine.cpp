#include "matching_engine.hpp"

MatchingEngine::MatchingEngine(std::size_t num_symbols, std::size_t pool_capacity_per_symbol,
                                std::vector<InboundQueue*> input_queues, OutboundQueue& output_queue)
    : input_queues_(std::move(input_queues)), output_queue_(output_queue) {
    pools_.reserve(num_symbols);
    books_.reserve(num_symbols);
    for (std::size_t i = 0; i < num_symbols; ++i) {
        pools_.push_back(std::make_unique<OrderNodePool>(pool_capacity_per_symbol));
        books_.push_back(std::make_unique<OrderBook>(*pools_.back()));
    }
}

void MatchingEngine::dispatch(const InboundMessage& msg, std::vector<Trade>& scratch_trades) {
    if (msg.symbol_id >= books_.size()) return; // malformed message, drop
    OrderBook& book = *books_[msg.symbol_id];

    if (msg.type == MsgType::New) {
        scratch_trades.clear();
        const uint64_t t_now = now_ns();
        book.add_limit_order(msg.order_id, msg.side, msg.price, msg.quantity, msg.symbol_id,
                              msg.t_enqueue_ns, t_now, scratch_trades);
        for (const Trade& t : scratch_trades) {
            // Outbound queue is sized generously; if it's ever full we spin
            // briefly rather than drop a trade (trades must never be lost).
            while (!output_queue_.try_push(t)) { /* spin */ }
        }
    } else { // Cancel
        book.cancel_order(msg.order_id);
    }
}

void MatchingEngine::run(const std::atomic<bool>& producers_done, std::atomic<uint64_t>& processed_count) {
    std::vector<Trade> scratch_trades;
    scratch_trades.reserve(8);

    uint64_t local_processed = 0;
    InboundMessage msg;

    for (;;) {
        bool any_message = false;
        for (InboundQueue* q : input_queues_) {
            if (q->try_pop(msg)) {
                any_message = true;
                dispatch(msg, scratch_trades);
                ++local_processed;
            }
        }

        if (!any_message) {
            if (producers_done.load(std::memory_order_acquire)) {
                // One last sweep in case a producer pushed its final message
                // between our last poll and the flag being observed.
                bool drained_more = false;
                for (InboundQueue* q : input_queues_) {
                    while (q->try_pop(msg)) {
                        drained_more = true;
                        dispatch(msg, scratch_trades);
                        ++local_processed;
                    }
                }
                if (!drained_more) break;
            }
        }
    }

    processed_count.store(local_processed, std::memory_order_release);
}
