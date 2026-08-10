#include "order_book.hpp"

void OrderBook::level_push_back(PriceLevel& level, OrderNode* node) {
    node->prev = level.tail;
    node->next = nullptr;
    if (level.tail) level.tail->next = node;
    else level.head = node;
    level.tail = node;
    level.total_qty += node->quantity;
}

void OrderBook::level_unlink(PriceLevel& level, OrderNode* node) {
    if (node->prev) node->prev->next = node->next;
    else level.head = node->next;
    if (node->next) node->next->prev = node->prev;
    else level.tail = node->prev;
    node->prev = node->next = nullptr;
}

void OrderBook::add_limit_order(uint64_t order_id, Side side, int64_t price, uint32_t quantity,
                                 uint32_t symbol_id, uint64_t t_enqueue, uint64_t t_now,
                                 std::vector<Trade>& out_trades) {
    uint32_t remaining = quantity;

    if (side == Side::Buy) {
        // A buy crosses any ask priced at or below our limit price.
        match_against(asks_, [&](int64_t ask_price) { return ask_price <= price; },
                      order_id, remaining, symbol_id, t_enqueue, t_now, out_trades);
    } else {
        // A sell crosses any bid priced at or above our limit price.
        match_against(bids_, [&](int64_t bid_price) { return bid_price >= price; },
                      order_id, remaining, symbol_id, t_enqueue, t_now, out_trades);
    }

    if (remaining == 0) return; // fully filled, nothing rests

    OrderNode* node = pool_.acquire();
    if (node == nullptr) return; // pool exhausted; in production this would be a hard error/alert

    node->order_id = order_id;
    node->quantity = remaining;
    node->price = price;
    node->side = side;

    if (side == Side::Buy) {
        level_push_back(bids_[price], node);
    } else {
        level_push_back(asks_[price], node);
    }
    index_[order_id] = node;
}

bool OrderBook::cancel_order(uint64_t order_id) {
    auto it = index_.find(order_id);
    if (it == index_.end()) return false;

    OrderNode* node = it->second;
    if (node->side == Side::Buy) {
        auto level_it = bids_.find(node->price);
        if (level_it != bids_.end()) {
            level_unlink(level_it->second, node);
            level_it->second.total_qty -= node->quantity;
            if (level_it->second.head == nullptr) bids_.erase(level_it);
        }
    } else {
        auto level_it = asks_.find(node->price);
        if (level_it != asks_.end()) {
            level_unlink(level_it->second, node);
            level_it->second.total_qty -= node->quantity;
            if (level_it->second.head == nullptr) asks_.erase(level_it);
        }
    }
    index_.erase(it);
    pool_.release(node);
    return true;
}
