#include "bloom.h"

#include <cstring>

namespace lsm {

uint64_t Hash64(std::string_view key) {  // MurmurHash64A
  const uint64_t m = 0xc6a4a7935bd1e995ull;
  const int r = 47;
  uint64_t h = 0x5bd1e995ull ^ (key.size() * m);
  const char* p = key.data();
  size_t n = key.size();
  while (n >= 8) {
    uint64_t k; std::memcpy(&k, p, 8);
    k *= m; k ^= k >> r; k *= m;
    h ^= k; h *= m;
    p += 8; n -= 8;
  }
  uint64_t tail = 0;
  std::memcpy(&tail, p, n);
  if (n) { h ^= tail; h *= m; }
  h ^= h >> r; h *= m; h ^= h >> r;
  return h;
}

void BloomFilter::Create(const std::vector<uint64_t>& hashes, int bits_per_key, std::string* dst) {
  int k = static_cast<int>(bits_per_key * 0.69);
  if (k < 1) k = 1;
  if (k > 30) k = 30;
  size_t bits = hashes.size() * bits_per_key;
  if (bits < 64) bits = 64;
  size_t bytes = (bits + 7) / 8;
  bits = bytes * 8;
  size_t init = dst->size();
  dst->resize(init + bytes, '\0');
  dst->push_back(static_cast<char>(k));
  char* array = dst->data() + init;
  for (uint64_t hash : hashes) {
    uint32_t h = static_cast<uint32_t>(hash);
    uint32_t delta = (h >> 17) | (h << 15);
    for (int j = 0; j < k; j++) {
      uint32_t bitpos = h % bits;
      array[bitpos / 8] |= (1 << (bitpos % 8));
      h += delta;
    }
  }
}

bool BloomFilter::MayMatch(uint64_t hash, std::string_view filter) {
  if (filter.size() < 2) return true;
  size_t bits = (filter.size() - 1) * 8;
  int k = static_cast<unsigned char>(filter.back());
  if (k > 30) return true;
  uint32_t h = static_cast<uint32_t>(hash);
  uint32_t delta = (h >> 17) | (h << 15);
  for (int j = 0; j < k; j++) {
    uint32_t bitpos = h % bits;
    if ((filter[bitpos / 8] & (1 << (bitpos % 8))) == 0) return false;
    h += delta;
  }
  return true;
}

}  // namespace lsm
