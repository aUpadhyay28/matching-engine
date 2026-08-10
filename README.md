# Matching Engine

A toy but architecturally-real limit order book matching engine in C++20:
lock-free multi-threaded ingestion, price-time priority matching, a
synthetic load generator, and latency histograms (p50/p90/p99/p99.9).

## Architecture

```
Producer thread 0 ──▶ SPSC queue 0 ──┐
Producer thread 1 ──▶ SPSC queue 1 ──┼──▶ Matching Engine thread ──▶ SPSC queue ──▶ Stats thread
Producer thread N ──▶ SPSC queue N ──┘      (owns all OrderBooks)      (trades)      (histogram)
```

**Per-producer SPSC queues, not one shared MPSC queue.** Each producer
thread gets its own lock-free ring buffer; the engine round-robins across
them. This means producers never contend with each other for a slot — no
CAS loop, no retry storm under load. It's the same idea as per-connection
ingress queues in real market data / order entry gateways.

**Single matching-engine thread, zero locks on book state.** Exactly one
thread is ever allowed to touch an `OrderBook`. That single-writer
invariant *is* the synchronization mechanism — there's nothing to lock
because there's no concurrent access to serialize. This is the standard
HFT pattern: shard state by symbol (or here, by "the whole book") onto one
thread, and never let anything else near it.

**No allocation during matching.** `OrderNodePool` pre-allocates all order
nodes up front and hands them out via a free-list. Resting/filling/
cancelling an order is just pointer manipulation — no `malloc`, no
allocator lock, no unpredictable latency from the heap.

**Integer prices ("ticks"), never floating point.** Money as `int64_t`
avoids FP rounding creating phantom crosses or off-by-a-cent bugs.

**Intrusive linked list per price level.** Each `PriceLevel` is a FIFO
(time priority) of pool-allocated nodes. Combined with `order_id → node*`
lookup, cancel is O(1): unlink + free, no scanning.

## Known limitation of this implementation

`OrderBook` uses `std::map<price, PriceLevel>` for both sides, giving
O(log levels) best-price access. For a typical exchange's bounded tick
range, a **flat array indexed by price ("price ladder")** would give O(1)
best-price access and much better cache locality — that's the natural
next optimization and is a well-known technique in production engines.
Left as `std::map` here for clarity and because level counts stay small
in this simulation; noted so it's clear this is a conscious trade-off,
not an oversight.

## Build

Requires g++ with C++20 support and pthreads. No external dependencies.

```
make          # builds ./matching_engine (release, -O3 -march=native)
make test     # builds and runs the correctness test suite
make test-asan  # same, but instrumented with ASan/UBSan
make clean
```

## Run

```
./matching_engine [--producers N] [--symbols N] [--messages N]
```

- `--producers` — number of concurrent producer threads (default 4)
- `--symbols` — number of distinct symbols traded (default 4)
- `--messages` — messages generated *per producer* (default 2,000,000)

Each producer generates New orders (random side, price within a tight
band around a mid price so orders actually cross and produce trades) and
occasional Cancels (default 15% of traffic) against its own previously
sent live orders.

Output reports total throughput and end-to-end latency from
"order enqueued by producer" to "trade produced by the engine",
measured via `std::chrono::steady_clock` and reported at p50/p90/p99/p99.9.

## Correctness

`src/test_order_book.cpp` is a deterministic, single-threaded test suite
(no timing dependence) covering:
- partial fills and exact fills
- FIFO (time priority) ordering within a price level
- price priority across levels
- cancel removing an order from future matching, including double-cancel
- an aggressive order sweeping multiple price levels in one call

Run with `make test`. All checks are also verified clean under
AddressSanitizer + UndefinedBehaviorSanitizer via `make test-asan`.

## A note on the numbers you'll see if you run this in a constrained sandbox

This was developed and benchmarked in a **single-core** sandbox. With
producer, engine, and stats threads all busy-spinning against each other
for one core, the OS scheduler thrashes between them and you'll see
latency numbers in the milliseconds — that's scheduling contention, not
the algorithm. Throughput (~2M msgs/sec even on 1 core) and correctness
(message-sent count == message-processed count, exactly, every run) are
still meaningful signals on a single core; latency numbers are not.

**Run this on an actual multi-core machine** (any modern laptop/desktop
works) to see representative numbers — with dedicated cores for the
producer(s), the engine, and the stats thread, you should expect
end-to-end latencies in the hundreds of nanoseconds to low microseconds
per matched order, and throughput scaling with producer count until the
single matching-engine thread saturates (which is the expected
bottleneck of this single-writer design — see "Where to go next" below).

## Where to go next

- **Price ladder** (flat array by tick) instead of `std::map` for O(1)
  best price.
- **Shard by symbol across multiple matching-engine threads** once one
  thread saturates — each thread owns a disjoint subset of symbols, so
  the single-writer-per-book invariant is preserved per shard.
- **Pin threads to cores** (`pthread_setaffinity_np`) and consider
  `SCHED_FIFO` for the engine thread to reduce scheduling jitter.
- **Market data output**: serialize `Trade`/book-update events to a
  binary wire format (e.g. ITCH-like) instead of an in-process struct.
- **Order types**: IOC/FOK, stop orders, iceberg orders.
- Replace the linear-bucket `LatencyHistogram` with HdrHistogram-style
  log-linear buckets for better resolution across a wide latency range.

## File layout

```
include/
  spsc_queue.hpp        lock-free single-producer/single-consumer ring buffer
  types.hpp              InboundMessage, Trade, Side/MsgType enums
  order_node_pool.hpp     pre-allocated free-list pool for order nodes
  order_book.hpp          OrderBook class (template matching logic inlined)
  matching_engine.hpp      MatchingEngine class
  latency_histogram.hpp    fixed-bucket latency histogram
src/
  order_book.cpp           OrderBook non-template method implementations
  matching_engine.cpp      MatchingEngine implementation (drain/dispatch loop)
  main.cpp                 load generator, thread wiring, reporting
  test_order_book.cpp      deterministic correctness tests
Makefile
```
