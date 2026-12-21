#pragma once
#include <atomic>
#include <cstddef>
#include <memory>
#include <vector>

namespace lsm {

class Arena {
 public:
  Arena() = default;
  Arena(const Arena&) = delete;
  Arena& operator=(const Arena&) = delete;

  char* Allocate(size_t bytes) {
    used_.fetch_add(bytes, std::memory_order_relaxed);
    if (bytes <= remaining_) { char* r = ptr_; ptr_ += bytes; remaining_ -= bytes; return r; }
    return AllocateFallback(bytes);
  }
  char* AllocateAligned(size_t bytes) {
    constexpr size_t align = alignof(void*);
    size_t mod = reinterpret_cast<uintptr_t>(ptr_) & (align - 1);
    size_t slop = mod == 0 ? 0 : align - mod;
    size_t needed = bytes + slop;
    used_.fetch_add(needed, std::memory_order_relaxed);
    if (needed <= remaining_) { char* r = ptr_ + slop; ptr_ += needed; remaining_ -= needed; return r; }
    return AllocateFallback(bytes);  // fresh blocks are aligned
  }
  // Bytes handed out (not block reservations), so small write buffers behave.
  size_t MemoryUsage() const { return used_.load(std::memory_order_relaxed); }
  size_t BlockBytes() const { return usage_.load(std::memory_order_relaxed); }

 private:
  static constexpr size_t kBlock = 64 * 1024;
  char* AllocateFallback(size_t bytes) {
    if (bytes > kBlock / 4) return NewBlock(bytes);
    ptr_ = NewBlock(kBlock);
    remaining_ = kBlock;
    char* r = ptr_; ptr_ += bytes; remaining_ -= bytes;
    return r;
  }
  char* NewBlock(size_t n) {
    blocks_.emplace_back(new char[n]);
    usage_.fetch_add(n + sizeof(char*), std::memory_order_relaxed);
    return blocks_.back().get();
  }
  char* ptr_ = nullptr;
  size_t remaining_ = 0;
  std::vector<std::unique_ptr<char[]>> blocks_;
  std::atomic<size_t> usage_{0};
  std::atomic<size_t> used_{0};
};

}  // namespace lsm
