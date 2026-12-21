#pragma once
// Data/index block: entries (varint klen, key, varint vlen, value) ...
//                   | fixed32 offset[i] x n | fixed32 n
// followed in the file by a fixed32 crc32c trailer. Entries are binary searched
// via the offset array.
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "lsm/coding.h"
#include "lsm/iterator.h"

namespace lsm {

struct BlockHandle {
  uint64_t offset = 0;
  uint64_t size = 0;  // excludes the 4-byte crc trailer
  void EncodeTo(std::string* dst) const { PutVarint64(dst, offset); PutVarint64(dst, size); }
  bool DecodeFrom(std::string_view* in) { return GetVarint64(in, &offset) && GetVarint64(in, &size); }
};

class BlockBuilder {
 public:
  void Add(std::string_view key, std::string_view value);
  std::string_view Finish();
  void Reset() { buf_.clear(); offsets_.clear(); finished_ = false; }
  size_t CurrentSizeEstimate() const { return buf_.size() + offsets_.size() * 4 + 4; }
  bool empty() const { return offsets_.empty(); }
  size_t NumEntries() const { return offsets_.size(); }

 private:
  std::string buf_;
  std::vector<uint32_t> offsets_;
  bool finished_ = false;
};

class Block {
 public:
  explicit Block(std::string contents);
  size_t size() const { return data_.size(); }
  uint32_t NumEntries() const { return n_; }
  bool ok() const { return ok_; }
  // Internal-key ordered iterator (keys compared with CompareInternalKey).
  std::unique_ptr<Iterator> NewIterator() const;

 private:
  friend class BlockIter;
  std::string data_;
  uint32_t n_ = 0;
  size_t offsets_start_ = 0;
  bool ok_ = false;
};

}  // namespace lsm
