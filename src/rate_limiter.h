#pragma once
#include <chrono>
#include <cstdint>
#include <mutex>

namespace lsm {

// Token bucket on bytes. Request(n) blocks the caller until n bytes fit the budget.
class RateLimiter {
 public:
  explicit RateLimiter(uint64_t bytes_per_sec) : rate_(bytes_per_sec), last_(Clock::now()) {}
  void Request(uint64_t bytes);
  uint64_t rate() const { return rate_; }
  uint64_t total_bytes() const { return total_bytes_; }
  uint64_t total_sleep_micros() const { return total_sleep_micros_; }

 private:
  using Clock = std::chrono::steady_clock;
  std::mutex mu_;
  uint64_t rate_;
  double available_ = 0;  // may go negative: the debt is slept off
  Clock::time_point last_;
  uint64_t total_bytes_ = 0;
  uint64_t total_sleep_micros_ = 0;
};

}  // namespace lsm
