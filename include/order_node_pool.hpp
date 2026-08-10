#pragma once
#include <vector>
#include <cstdint>
#include "types.hpp"

// A resting order sitting in a price level's FIFO queue.
// Intrusive doubly-linked list node: no per-node heap allocation once the
// pool is warmed up, and O(1) unlink for cancels.
struct OrderNode {
    uint64_t  order_id = 0;
    uint32_t  quantity = 0;
    int64_t   price = 0;
    Side      side = Side::Buy;
    OrderNode* prev = nullptr;
    OrderNode* next = nullptr;
};

// Pre-allocates `capacity` nodes up front and hands them out / takes them
// back via a free list. acquire()/release() are O(1), no malloc/free, no
// allocator lock — this is what keeps order insertion/cancellation off the
// heap during matching.
class OrderNodePool {
public:
    explicit OrderNodePool(std::size_t capacity) : storage_(capacity) {
        free_list_.reserve(capacity);
        for (std::size_t i = capacity; i > 0; --i) {
            free_list_.push_back(&storage_[i - 1]);
        }
    }

    OrderNode* acquire() {
        if (free_list_.empty()) return nullptr; // pool exhausted
        OrderNode* n = free_list_.back();
        free_list_.pop_back();
        return n;
    }

    void release(OrderNode* n) {
        n->prev = n->next = nullptr;
        free_list_.push_back(n);
    }

private:
    std::vector<OrderNode> storage_;
    std::vector<OrderNode*> free_list_;
};
