#include "rate_limiter.h"

#include <thread>

namespace lsm {

void RateLimiter::Request(uint64_t bytes) {
  if (rate_ == 0) return;
  std::unique_lock<std::mutex> l(mu_);
  auto now = Clock::now();
  double elapsed = std::chrono::duration<double>(now - last_).count();
  last_ = now;
  available_ += elapsed * static_cast<double>(rate_);
  double burst = static_cast<double>(rate_) * 0.1;  // at most 100 ms of credit
  if (available_ > burst) available_ = burst;
  available_ -= static_cast<double>(bytes);
  total_bytes_ += bytes;
  if (available_ < 0) {
    double secs = -available_ / static_cast<double>(rate_);
    auto us = std::chrono::microseconds(static_cast<int64_t>(secs * 1e6));
    total_sleep_micros_ += us.count();
    l.unlock();
    std::this_thread::sleep_for(us);
  }
}

}  // namespace lsm
