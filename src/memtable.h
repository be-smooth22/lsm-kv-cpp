#pragma once
#include <memory>
#include <string>
#include <string_view>

#include "arena.h"
#include "lsm/internal_key.h"
#include "lsm/iterator.h"
#include "lsm/status.h"
#include "skiplist.h"

namespace lsm {

class MemTable {
 public:
  MemTable();
  MemTable(const MemTable&) = delete;
  MemTable& operator=(const MemTable&) = delete;

  size_t ApproximateMemoryUsage() const { return arena_.MemoryUsage(); }
  uint64_t NumEntries() const { return entries_; }
  // Entry: varint32(ik_len) | user_key | fixed64(seq<<8|type) | varint32(vlen) | value
  void Add(uint64_t seq, ValueType type, std::string_view key, std::string_view value);
  // Returns true if the newest version <= lookup seq is in this table; *s is
  // NotFound for a tombstone.
  bool Get(const LookupKey& key, std::string* value, Status* s) const;
  std::unique_ptr<Iterator> NewIterator() const;

 private:
  struct KeyComparator {
    int operator()(const char* a, const char* b) const;
  };
  friend class MemTableIterator;
  using Table = SkipList<const char*, KeyComparator>;
  Arena arena_;
  Table table_;
  uint64_t entries_ = 0;
};

}  // namespace lsm
