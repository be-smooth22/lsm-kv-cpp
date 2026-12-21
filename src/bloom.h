#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace lsm {

uint64_t Hash64(std::string_view key);

// Filter block: bitmap || u8 probes. Double hashing on the 64-bit key hash.
class BloomFilter {
 public:
  static void Create(const std::vector<uint64_t>& hashes, int bits_per_key, std::string* dst);
  static bool MayMatch(uint64_t hash, std::string_view filter);
};

}  // namespace lsm
