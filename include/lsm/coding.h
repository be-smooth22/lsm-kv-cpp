#pragma once
// Little-endian fixed and varint encoders (host is little-endian on arm64/x86-64).
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>

namespace lsm {

inline void PutFixed32(std::string* dst, uint32_t v) { char b[4]; std::memcpy(b, &v, 4); dst->append(b, 4); }
inline void PutFixed64(std::string* dst, uint64_t v) { char b[8]; std::memcpy(b, &v, 8); dst->append(b, 8); }
inline uint32_t DecodeFixed32(const char* p) { uint32_t v; std::memcpy(&v, p, 4); return v; }
inline uint64_t DecodeFixed64(const char* p) { uint64_t v; std::memcpy(&v, p, 8); return v; }

inline void PutVarint32(std::string* dst, uint32_t v) {
  while (v >= 128) { dst->push_back(static_cast<char>(v | 128)); v >>= 7; }
  dst->push_back(static_cast<char>(v));
}
inline void PutVarint64(std::string* dst, uint64_t v) {
  while (v >= 128) { dst->push_back(static_cast<char>(v | 128)); v >>= 7; }
  dst->push_back(static_cast<char>(v));
}

inline const char* GetVarint32Ptr(const char* p, const char* limit, uint32_t* v) {
  uint32_t result = 0;
  for (uint32_t shift = 0; shift <= 28 && p < limit; shift += 7) {
    uint32_t byte = static_cast<unsigned char>(*p++);
    if (byte & 128) {
      result |= (byte & 127) << shift;
    } else {
      result |= byte << shift;
      *v = result;
      return p;
    }
  }
  return nullptr;
}
inline const char* GetVarint64Ptr(const char* p, const char* limit, uint64_t* v) {
  uint64_t result = 0;
  for (uint32_t shift = 0; shift <= 63 && p < limit; shift += 7) {
    uint64_t byte = static_cast<unsigned char>(*p++);
    if (byte & 128) {
      result |= (byte & 127) << shift;
    } else {
      result |= byte << shift;
      *v = result;
      return p;
    }
  }
  return nullptr;
}
inline bool GetVarint32(std::string_view* in, uint32_t* v) {
  const char* p = in->data();
  const char* q = GetVarint32Ptr(p, p + in->size(), v);
  if (!q) return false;
  in->remove_prefix(q - p);
  return true;
}
inline bool GetVarint64(std::string_view* in, uint64_t* v) {
  const char* p = in->data();
  const char* q = GetVarint64Ptr(p, p + in->size(), v);
  if (!q) return false;
  in->remove_prefix(q - p);
  return true;
}
inline void PutLengthPrefixed(std::string* dst, std::string_view v) {
  PutVarint32(dst, static_cast<uint32_t>(v.size()));
  dst->append(v.data(), v.size());
}
inline bool GetLengthPrefixed(std::string_view* in, std::string_view* out) {
  uint32_t len;
  if (GetVarint32(in, &len) && in->size() >= len) {
    *out = in->substr(0, len);
    in->remove_prefix(len);
    return true;
  }
  return false;
}

}  // namespace lsm
