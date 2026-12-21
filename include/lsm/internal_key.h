#pragma once
// Internal key = user_key || fixed64((sequence << 8) | type).
// Ordering: user_key ascending, then sequence DESCENDING, so the newest
// version of a key is met first and a lookup for "as of seq S" seeks to
// (key, S, kTypeValue) and takes the first entry with the same user key.
#include <cstdint>
#include <string>
#include <string_view>

#include "lsm/coding.h"

namespace lsm {

enum ValueType : uint8_t { kTypeDeletion = 0, kTypeValue = 1 };
constexpr uint64_t kMaxSequence = (1ull << 56) - 1;

inline uint64_t PackSeqType(uint64_t seq, ValueType t) { return (seq << 8) | t; }

struct ParsedInternalKey {
  std::string_view user_key;
  uint64_t sequence = 0;
  ValueType type = kTypeValue;
};

inline void AppendInternalKey(std::string* dst, std::string_view ukey, uint64_t seq, ValueType t) {
  dst->append(ukey.data(), ukey.size());
  PutFixed64(dst, PackSeqType(seq, t));
}
inline std::string MakeInternalKey(std::string_view ukey, uint64_t seq, ValueType t) {
  std::string s;
  AppendInternalKey(&s, ukey, seq, t);
  return s;
}
inline bool ParseInternalKey(std::string_view ik, ParsedInternalKey* out) {
  if (ik.size() < 8) return false;
  uint64_t packed = DecodeFixed64(ik.data() + ik.size() - 8);
  out->user_key = ik.substr(0, ik.size() - 8);
  out->sequence = packed >> 8;
  out->type = static_cast<ValueType>(packed & 0xff);
  return out->type <= kTypeValue;
}
inline std::string_view ExtractUserKey(std::string_view ik) { return ik.substr(0, ik.size() - 8); }
inline uint64_t ExtractSequence(std::string_view ik) { return DecodeFixed64(ik.data() + ik.size() - 8) >> 8; }

inline int CompareInternalKey(std::string_view a, std::string_view b) {
  int r = ExtractUserKey(a).compare(ExtractUserKey(b));
  if (r == 0) {
    uint64_t pa = DecodeFixed64(a.data() + a.size() - 8);
    uint64_t pb = DecodeFixed64(b.data() + b.size() - 8);
    if (pa > pb) r = -1; else if (pa < pb) r = 1;
  }
  return r;
}

struct InternalKeyComparator {
  int operator()(std::string_view a, std::string_view b) const { return CompareInternalKey(a, b); }
};

// Memtable key = varint32(len) || internal key. LookupKey holds both views.
class LookupKey {
 public:
  LookupKey(std::string_view user_key, uint64_t seq) {
    PutVarint32(&rep_, static_cast<uint32_t>(user_key.size() + 8));
    start_ = rep_.size();
    AppendInternalKey(&rep_, user_key, seq, kTypeValue);
  }
  std::string_view memtable_key() const { return rep_; }
  std::string_view internal_key() const { return std::string_view(rep_).substr(start_); }
  std::string_view user_key() const { return std::string_view(rep_).substr(start_, rep_.size() - start_ - 8); }

 private:
  std::string rep_;
  size_t start_;
};

}  // namespace lsm
