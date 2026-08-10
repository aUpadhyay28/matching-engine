#include <iostream>
#include <iomanip>
#include <thread>
#include <vector>
#include <random>
#include <atomic>
#include <chrono>
#include <cstring>

#include "types.hpp"
#include "matching_engine.hpp"
#include "latency_histogram.hpp"

struct Config {
    unsigned num_producers   = 4;
    unsigned num_symbols     = 4;
    uint64_t messages_per_producer = 2'000'000;
    int64_t  mid_price       = 100'000; // ticks, e.g. cents -> $1000.00
    int64_t  spread_ticks    = 25;      // random orders placed within +/- this of mid
    uint32_t max_qty         = 100;
    double   cancel_ratio    = 0.15;    // fraction of messages that are cancels
};

// One producer thread: generates a stream of New/Cancel messages for a
// single "client" and pushes them into its own dedicated SPSC queue. Using
// tight spread relative to mid price guarantees a realistic amount of
// order crossing (i.e. actual trades, not just resting orders).
void producer_thread_fn(unsigned thread_idx, const Config& cfg, InboundQueue& queue,
                         std::atomic<uint64_t>& sent_count) {
    std::mt19937_64 rng(0xC0FFEEu + thread_idx);
    std::uniform_int_distribution<int64_t> price_offset(-cfg.spread_ticks, cfg.spread_ticks);
    std::uniform_int_distribution<uint32_t> qty_dist(1, cfg.max_qty);
    std::uniform_int_distribution<uint32_t> symbol_dist(0, cfg.num_symbols - 1);
    std::uniform_int_distribution<int> side_dist(0, 1);
    std::uniform_real_distribution<double> action_roll(0.0, 1.0);

    std::vector<uint64_t> live_ids;
    live_ids.reserve(4096);

    const uint64_t id_base = static_cast<uint64_t>(thread_idx) << 48;
    uint64_t local_counter = 0;

    for (uint64_t i = 0; i < cfg.messages_per_producer; ++i) {
        InboundMessage msg{};

        const bool try_cancel = action_roll(rng) < cfg.cancel_ratio && !live_ids.empty();
        if (try_cancel) {
            std::uniform_int_distribution<std::size_t> pick(0, live_ids.size() - 1);
            std::size_t idx = pick(rng);
            msg.type = MsgType::Cancel;
            msg.order_id = live_ids[idx];
            // swap-remove: O(1), order doesn't matter for this bookkeeping list
            live_ids[idx] = live_ids.back();
            live_ids.pop_back();
        } else {
            msg.type = MsgType::New;
            msg.order_id = id_base | (local_counter++);
            msg.symbol_id = symbol_dist(rng);
            msg.side = side_dist(rng) == 0 ? Side::Buy : Side::Sell;
            msg.price = cfg.mid_price + price_offset(rng);
            msg.quantity = qty_dist(rng);
            if (live_ids.size() < 100000) live_ids.push_back(msg.order_id);
        }

        msg.t_enqueue_ns = now_ns();

        while (!queue.try_push(msg)) {
            // Backpressure: engine hasn't drained yet, spin. In a real
            // system you'd size the queue so this is rare on the happy path.
            std::this_thread::yield();
        }
        sent_count.fetch_add(1, std::memory_order_relaxed);
    }
}

void stats_thread_fn(OutboundQueue& queue, const std::atomic<bool>& engine_done,
                      LatencyHistogram& hist, std::atomic<uint64_t>& trade_count) {
    Trade t;
    uint64_t local_trades = 0;
    for (;;) {
        bool any = false;
        while (queue.try_pop(t)) {
            any = true;
            const uint64_t latency_ns = t.t_matched_ns - t.t_enqueue_ns;
            hist.record(latency_ns);
            ++local_trades;
        }
        if (!any && engine_done.load(std::memory_order_acquire)) {
            while (queue.try_pop(t)) {
                hist.record(t.t_matched_ns - t.t_enqueue_ns);
                ++local_trades;
            }
            break;
        }
    }
    trade_count.store(local_trades, std::memory_order_release);
}

int main(int argc, char** argv) {
    Config cfg;

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--producers") == 0 && i + 1 < argc) cfg.num_producers = std::stoul(argv[++i]);
        else if (std::strcmp(argv[i], "--symbols") == 0 && i + 1 < argc) cfg.num_symbols = std::stoul(argv[++i]);
        else if (std::strcmp(argv[i], "--messages") == 0 && i + 1 < argc) cfg.messages_per_producer = std::stoull(argv[++i]);
    }

    std::cout << "=== Matching Engine Benchmark ===\n"
              << "producers=" << cfg.num_producers
              << " symbols=" << cfg.num_symbols
              << " messages/producer=" << cfg.messages_per_producer
              << " total_messages=" << (uint64_t)cfg.num_producers * cfg.messages_per_producer
              << "\n\n";

    std::vector<std::unique_ptr<InboundQueue>> inbound_storage;
    std::vector<InboundQueue*> inbound_ptrs;
    for (unsigned i = 0; i < cfg.num_producers; ++i) {
        inbound_storage.push_back(std::make_unique<InboundQueue>());
        inbound_ptrs.push_back(inbound_storage.back().get());
    }
    auto outbound_queue = std::make_unique<OutboundQueue>();

    MatchingEngine engine(cfg.num_symbols, /*pool_capacity_per_symbol=*/1u << 20, inbound_ptrs, *outbound_queue);

    std::atomic<bool> producers_done{false};
    std::atomic<bool> engine_done{false};
    std::atomic<uint64_t> processed_count{0};
    std::atomic<uint64_t> trade_count{0};
    std::vector<std::atomic<uint64_t>> sent_counts(cfg.num_producers);
    for (auto& c : sent_counts) c.store(0);

    LatencyHistogram hist;

    const auto t_start = std::chrono::steady_clock::now();

    std::thread engine_thread([&]() {
        engine.run(producers_done, processed_count);
        engine_done.store(true, std::memory_order_release);
    });

    std::thread stats_thread(stats_thread_fn, std::ref(*outbound_queue), std::cref(engine_done),
                              std::ref(hist), std::ref(trade_count));

    std::vector<std::thread> producers;
    producers.reserve(cfg.num_producers);
    for (unsigned i = 0; i < cfg.num_producers; ++i) {
        producers.emplace_back(producer_thread_fn, i, std::cref(cfg), std::ref(*inbound_ptrs[i]),
                                std::ref(sent_counts[i]));
    }

    for (auto& t : producers) t.join();
    producers_done.store(true, std::memory_order_release);

    engine_thread.join();
    stats_thread.join();

    const auto t_end = std::chrono::steady_clock::now();
    const double elapsed_sec = std::chrono::duration<double>(t_end - t_start).count();

    uint64_t total_sent = 0;
    for (auto& c : sent_counts) total_sent += c.load();

    std::cout << std::fixed << std::setprecision(3);
    std::cout << "Elapsed:            " << elapsed_sec << " s\n";
    std::cout << "Messages sent:      " << total_sent << "\n";
    std::cout << "Messages processed: " << processed_count.load() << "\n";
    std::cout << "Trades matched:     " << trade_count.load() << "\n";
    std::cout << "Throughput:         " << (total_sent / elapsed_sec / 1e6) << " M msgs/sec\n\n";

    std::cout << "--- End-to-end latency (enqueue -> matched), ns ---\n";
    std::cout << "count: " << hist.count() << "\n";
    std::cout << "min:   " << hist.min() << " ns\n";
    std::cout << "p50:   " << hist.percentile(50.0) << " ns\n";
    std::cout << "p90:   " << hist.percentile(90.0) << " ns\n";
    std::cout << "p99:   " << hist.percentile(99.0) << " ns\n";
    std::cout << "p99.9: " << hist.percentile(99.9) << " ns\n";
    std::cout << "max:   " << hist.max() << " ns\n";

    return 0;
}
