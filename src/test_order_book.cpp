// Deterministic, single-threaded correctness checks for OrderBook.
// Run separately from the throughput benchmark since correctness shouldn't
// depend on scheduling/timing at all.
#include <cassert>
#include <iostream>
#include <vector>
#include "order_book.hpp"

static int g_failures = 0;
#define CHECK(cond) do { \
    if (!(cond)) { std::cerr << "FAIL: " << #cond << " at line " << __LINE__ << "\n"; ++g_failures; } \
    else { std::cout << "OK:   " << #cond << "\n"; } \
} while (0)

int main() {
    // --- Test 1: resting order, no cross, then a fully-crossing order ---
    {
        OrderNodePool pool(1024);
        OrderBook book(pool);
        std::vector<Trade> trades;

        // Rest a buy at 100 for qty 10.
        book.add_limit_order(/*id=*/1, Side::Buy, /*price=*/100, /*qty=*/10, /*symbol=*/0, 0, 0, trades);
        CHECK(trades.empty());
        CHECK(book.bid_levels() == 1);

        // A sell at 100 for qty 4 should partially fill against it.
        book.add_limit_order(/*id=*/2, Side::Sell, 100, 4, 0, 0, 0, trades);
        CHECK(trades.size() == 1);
        CHECK(trades[0].resting_order_id == 1);
        CHECK(trades[0].aggressing_order_id == 2);
        CHECK(trades[0].quantity == 4);
        CHECK(trades[0].price == 100); // trade prints at resting order's price
        CHECK(book.bid_levels() == 1); // resting order still has 6 left

        // A sell at 100 for qty 6 should exactly finish it off.
        trades.clear();
        book.add_limit_order(/*id=*/3, Side::Sell, 100, 6, 0, 0, 0, trades);
        CHECK(trades.size() == 1);
        CHECK(trades[0].quantity == 6);
        CHECK(book.bid_levels() == 0); // level fully drained
    }

    // --- Test 2: price-time priority (FIFO within a price level) ---
    {
        OrderNodePool pool(1024);
        OrderBook book(pool);
        std::vector<Trade> trades;

        book.add_limit_order(1, Side::Buy, 100, 5, 0, 0, 0, trades); // first in line
        book.add_limit_order(2, Side::Buy, 100, 5, 0, 0, 0, trades); // second in line
        trades.clear();

        // An aggressive sell for 5 should match order 1 first (time priority),
        // not order 2, even though both are at the same price.
        book.add_limit_order(3, Side::Sell, 100, 5, 0, 0, 0, trades);
        CHECK(trades.size() == 1);
        CHECK(trades[0].resting_order_id == 1);
        CHECK(book.bid_levels() == 1); // order 2 still resting
    }

    // --- Test 3: price priority (better price matched before worse price) ---
    {
        OrderNodePool pool(1024);
        OrderBook book(pool);
        std::vector<Trade> trades;

        book.add_limit_order(1, Side::Buy, 99, 5, 0, 0, 0, trades);  // worse bid
        book.add_limit_order(2, Side::Buy, 101, 5, 0, 0, 0, trades); // better bid
        trades.clear();

        // A sell at 99 crosses both, but should hit the better (higher) bid first.
        book.add_limit_order(3, Side::Sell, 99, 5, 0, 0, 0, trades);
        CHECK(trades.size() == 1);
        CHECK(trades[0].resting_order_id == 2);
        CHECK(trades[0].price == 101);
    }

    // --- Test 4: cancel removes an order so it can no longer be matched ---
    {
        OrderNodePool pool(1024);
        OrderBook book(pool);
        std::vector<Trade> trades;

        book.add_limit_order(1, Side::Buy, 100, 5, 0, 0, 0, trades);
        bool cancelled = book.cancel_order(1);
        CHECK(cancelled);
        CHECK(book.bid_levels() == 0);

        // Cancelling again should fail (already gone).
        CHECK(book.cancel_order(1) == false);

        // A sell at 100 should now rest instead of matching anything.
        book.add_limit_order(2, Side::Sell, 100, 5, 0, 0, 0, trades);
        CHECK(trades.empty());
        CHECK(book.ask_levels() == 1);
    }

    // --- Test 5: order walks multiple price levels ---
    {
        OrderNodePool pool(1024);
        OrderBook book(pool);
        std::vector<Trade> trades;

        book.add_limit_order(1, Side::Sell, 100, 5, 0, 0, 0, trades);
        book.add_limit_order(2, Side::Sell, 101, 5, 0, 0, 0, trades);
        trades.clear();

        // A buy at 101 for qty 8 should sweep all of level 100 (5) then
        // partially fill at level 101 (3), leaving 2 resting at 101.
        book.add_limit_order(3, Side::Buy, 101, 8, 0, 0, 0, trades);
        CHECK(trades.size() == 2);
        CHECK(trades[0].price == 100 && trades[0].quantity == 5);
        CHECK(trades[1].price == 101 && trades[1].quantity == 3);
        CHECK(book.ask_levels() == 1); // only the partially-filled 101 level remains
    }

    std::cout << "\n" << (g_failures == 0 ? "ALL TESTS PASSED" : "TESTS FAILED") << " (" << g_failures << " failures)\n";
    return g_failures == 0 ? 0 : 1;
}
