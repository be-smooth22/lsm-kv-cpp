#pragma once
#include <atomic>
#include <cstdint>
#include <list>
#include <memory>
#include <mutex>
#include <unordered_map>

#include "block.h"

namespace lsm {

// LRU cache of parsed blocks keyed by (file number, block offset), charged by bytes.
class BlockCache {
 public:
  explicit BlockCache(size_t capacity) : capacity_(capacity) {}
  std::shared_ptr<Block> Lookup(uint64_t file, uint64_t offset);
  void Insert(uint64_t file, uint64_t offset, std::shared_ptr<Block> block);
  size_t Usage() const { std::lock_guard<std::mutex> l(mu_); return usage_; }
  size_t capacity() const { return capacity_; }
  uint64_t hits() const { return hits_.load(std::memory_order_relaxed); }
  uint64_t misses() const { return misses_.load(std::memory_order_relaxed); }

 private:
  struct Key {
    uint64_t file, offset;
    bool operator==(const Key& o) const { return file == o.file && offset == o.offset; }
  };
  struct KeyHash {
    size_t operator()(const Key& k) const { return std::hash<uint64_t>()(k.file * 0x9E3779B97F4A7C15ull ^ k.offset); }
  };
  struct Entry { Key key; std::shared_ptr<Block> block; size_t charge; };
  mutable std::mutex mu_;
  size_t capacity_;
  size_t usage_ = 0;
  std::list<Entry> lru_;  // front = most recent
  std::unordered_map<Key, std::list<Entry>::iterator, KeyHash> map_;
  std::atomic<uint64_t> hits_{0}, misses_{0};
};

}  // namespace lsm
