#pragma once
#include <vector>
#include <cstdint>
#include <cmath>
#include <algorithm>

// Fixed-width linear-bucket histogram over nanoseconds.
// Single-writer (the stats thread owns this), so no atomics needed here —
// deliberately kept off the matching engine's hot path entirely.
class LatencyHistogram {
public:
    explicit LatencyHistogram(uint64_t max_ns = 2'000'000 /* 2 ms */, std::size_t num_buckets = 200'000)
        : max_ns_(max_ns),
          bucket_width_ns_(std::max<uint64_t>(1, max_ns / num_buckets)),
          counts_(num_buckets + 1, 0) {}

    void record(uint64_t latency_ns) {
        const std::size_t idx = (latency_ns >= max_ns_)
                                     ? counts_.size() - 1
                                     : static_cast<std::size_t>(latency_ns / bucket_width_ns_);
        counts_[idx]++;
        total_++;
        if (latency_ns > max_observed_ns_) max_observed_ns_ = latency_ns;
        if (total_ == 1 || latency_ns < min_observed_ns_) min_observed_ns_ = latency_ns;
    }

    // Nearest-rank percentile estimate, accurate to within one bucket width.
    uint64_t percentile(double p) const {
        if (total_ == 0) return 0;
        const uint64_t target = static_cast<uint64_t>(std::ceil(p / 100.0 * static_cast<double>(total_)));
        uint64_t cumulative = 0;
        for (std::size_t i = 0; i < counts_.size(); ++i) {
            cumulative += counts_[i];
            if (cumulative >= target) {
                return static_cast<uint64_t>(i) * bucket_width_ns_;
            }
        }
        return max_observed_ns_;
    }

    uint64_t count() const { return total_; }
    uint64_t max() const { return max_observed_ns_; }
    uint64_t min() const { return total_ ? min_observed_ns_ : 0; }

private:
    uint64_t max_ns_;
    uint64_t bucket_width_ns_;
    std::vector<uint64_t> counts_;
    uint64_t total_ = 0;
    uint64_t max_observed_ns_ = 0;
    uint64_t min_observed_ns_ = 0;
};
