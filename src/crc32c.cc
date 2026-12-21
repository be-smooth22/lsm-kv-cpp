#include "lsm/crc32c.h"

#if defined(__ARM_FEATURE_CRC32)
#include <arm_acle.h>
#endif

namespace lsm {

namespace {
struct Table {
  uint32_t t[256];
  Table() {
    for (uint32_t i = 0; i < 256; i++) {
      uint32_t c = i;
      for (int k = 0; k < 8; k++) c = (c & 1) ? (0x82F63B78u ^ (c >> 1)) : (c >> 1);
      t[i] = c;
    }
  }
};
[[maybe_unused]] const Table& table() { static Table tb; return tb; }
}  // namespace

uint32_t Crc32c(const char* data, size_t n, uint32_t init) {
  uint32_t crc = ~init;
  const unsigned char* p = reinterpret_cast<const unsigned char*>(data);
#if defined(__ARM_FEATURE_CRC32)
  while (n >= 8) {
    uint64_t v;
    __builtin_memcpy(&v, p, 8);
    crc = __crc32cd(crc, v);
    p += 8; n -= 8;
  }
  while (n > 0) { crc = __crc32cb(crc, *p++); n--; }
#else
  const Table& tb = table();
  while (n > 0) { crc = tb.t[(crc ^ *p++) & 0xff] ^ (crc >> 8); n--; }
#endif
  return ~crc;
}

}  // namespace lsm
