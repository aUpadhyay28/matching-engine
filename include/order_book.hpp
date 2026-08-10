#pragma once
#include <map>
#include <unordered_map>
#include <vector>
#include <functional>
#include <algorithm>
#include "types.hpp"
#include "order_node_pool.hpp"

// Single-symbol limit order book with price-time priority matching.
//
// Design notes:
//  - Bids keyed descending (best bid = highest price = begin()), asks keyed
//    ascending (best ask = lowest price = begin()). Both are std::map so
//    price levels are ordered automatically; a further optimization for a
//    bounded tick range would be a flat vector indexed by price ("price
//    ladder"), trading memory for O(1) best-price access instead of
//    O(log levels). Noted in README as a next step.
//  - Each price level is a FIFO (time priority) implemented as an intrusive
//    linked list over pool-allocated nodes — no allocation during matching.
//  - This class is NOT thread-safe by design: exactly one thread (the
//    matching engine thread that owns this symbol) is ever allowed to call
//    into it. That's what lets us skip locking entirely.
class OrderBook {
public:
    explicit OrderBook(OrderNodePool& pool) : pool_(pool) {}

    // Processes a new limit order: matches it against the opposite side as
    // far as price allows, appends any resulting Trades to `out_trades`,
    // and rests any unfilled remainder in the book.
    void add_limit_order(uint64_t order_id, Side side, int64_t price, uint32_t quantity,
                          uint32_t symbol_id, uint64_t t_enqueue, uint64_t t_now,
                          std::vector<Trade>& out_trades);

    // O(1) cancel via the order_id index. Returns false if the id is unknown
    // (already filled/cancelled) — that's a normal race in a real system,
    // not an error.
    bool cancel_order(uint64_t order_id);

    std::size_t bid_levels() const { return bids_.size(); }
    std::size_t ask_levels() const { return asks_.size(); }

private:
    struct PriceLevel {
        OrderNode* head = nullptr; // oldest order at this price (front of FIFO)
        OrderNode* tail = nullptr; // newest order at this price
        uint64_t   total_qty = 0;
    };

    void level_push_back(PriceLevel& level, OrderNode* node);
    void level_unlink(PriceLevel& level, OrderNode* node);

    // Walks `resting_side` (bids_ or asks_) from the best price outward,
    // consuming resting orders while `crosses(level_price)` holds and the
    // aggressor still has quantity left. Fully filled resting orders are
    // unlinked, removed from the index, and returned to the pool.
    template <typename BookSide, typename CrossPred>
    void match_against(BookSide& resting_side, CrossPred crosses, uint64_t aggressing_id,
                        uint32_t& remaining, uint32_t symbol_id, uint64_t t_enqueue,
                        uint64_t t_now, std::vector<Trade>& out_trades) {
        auto it = resting_side.begin();
        while (remaining > 0 && it != resting_side.end() && crosses(it->first)) {
            PriceLevel& level = it->second;
            while (remaining > 0 && level.head != nullptr) {
                OrderNode* resting = level.head;
                const uint32_t traded_qty = std::min(remaining, resting->quantity);

                out_trades.push_back(Trade{resting->order_id, aggressing_id, symbol_id,
                                            resting->price, traded_qty, t_enqueue, t_now});

                remaining -= traded_qty;
                resting->quantity -= traded_qty;
                level.total_qty -= traded_qty;

                if (resting->quantity == 0) {
                    OrderNode* filled = resting;
                    level_unlink(level, filled);
                    index_.erase(filled->order_id);
                    pool_.release(filled);
                }
            }
            if (level.head == nullptr) {
                it = resting_side.erase(it);
            } else {
                ++it;
            }
        }
    }

    std::map<int64_t, PriceLevel, std::greater<int64_t>> bids_; // best bid first
    std::map<int64_t, PriceLevel, std::less<int64_t>>    asks_; // best ask first
    std::unordered_map<uint64_t, OrderNode*> index_;             // order_id -> node
    OrderNodePool& pool_;
};
