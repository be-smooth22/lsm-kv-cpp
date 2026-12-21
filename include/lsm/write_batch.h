#pragma once
#include <cstdint>
#include <string>
#include <string_view>

#include "lsm/status.h"

namespace lsm {

class MemTable;

// rep_: fixed64 sequence | fixed32 count | records (type u8, key lp, [value lp])
class WriteBatch {
 public:
  WriteBatch() { Clear(); }
  void Put(std::string_view key, std::string_view value);
  void Delete(std::string_view key);
  void Clear();
  uint32_t Count() const;
  size_t ByteSize() const { return rep_.size(); }
  std::string_view Data() const { return rep_; }

  class Handler {
   public:
    virtual ~Handler() = default;
    virtual void Put(std::string_view key, std::string_view value) = 0;
    virtual void Delete(std::string_view key) = 0;
  };
  Status Iterate(Handler* h) const;

  // internal
  static void SetSequence(WriteBatch* b, uint64_t seq);
  static uint64_t Sequence(const WriteBatch& b);
  static void Append(WriteBatch* dst, const WriteBatch& src);
  static void SetContents(WriteBatch* b, std::string_view contents);
  static Status InsertInto(const WriteBatch& b, MemTable* mem);

 private:
  void SetCount(uint32_t n);
  std::string rep_;
};

}  // namespace lsm
