#include "block_cache.h"

namespace lsm {

std::shared_ptr<Block> BlockCache::Lookup(uint64_t file, uint64_t offset) {
  std::lock_guard<std::mutex> l(mu_);
  auto it = map_.find(Key{file, offset});
  if (it == map_.end()) { misses_.fetch_add(1, std::memory_order_relaxed); return nullptr; }
  lru_.splice(lru_.begin(), lru_, it->second);
  hits_.fetch_add(1, std::memory_order_relaxed);
  return it->second->block;
}

void BlockCache::Insert(uint64_t file, uint64_t offset, std::shared_ptr<Block> block) {
  std::lock_guard<std::mutex> l(mu_);
  Key k{file, offset};
  size_t charge = block->size() + 64;
  auto it = map_.find(k);
  if (it != map_.end()) {
    usage_ -= it->second->charge;
    lru_.erase(it->second);
    map_.erase(it);
  }
  lru_.push_front(Entry{k, std::move(block), charge});
  map_[k] = lru_.begin();
  usage_ += charge;
  while (usage_ > capacity_ && lru_.size() > 1) {
    Entry& victim = lru_.back();
    usage_ -= victim.charge;
    map_.erase(victim.key);
    lru_.pop_back();
  }
}

}  // namespace lsm
