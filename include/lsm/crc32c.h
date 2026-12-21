#pragma once
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace lsm {
// CRC-32C (Castagnoli). Uses the ARMv8 CRC instructions when available.
uint32_t Crc32c(const char* data, size_t n, uint32_t init = 0);
inline uint32_t Crc32c(std::string_view s) { return Crc32c(s.data(), s.size()); }
}  // namespace lsm
