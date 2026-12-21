#include "memtable.h"

#include <cstring>

#include "lsm/coding.h"

namespace lsm {

namespace {
std::string_view GetLengthPrefixedAt(const char* p) {
  uint32_t len;
  p = GetVarint32Ptr(p, p + 5, &len);
  return std::string_view(p, len);
}
}  // namespace

int MemTable::KeyComparator::operator()(const char* a, const char* b) const {
  return CompareInternalKey(GetLengthPrefixedAt(a), GetLengthPrefixedAt(b));
}

MemTable::MemTable() : table_(KeyComparator(), &arena_) {}

void MemTable::Add(uint64_t seq, ValueType type, std::string_view key, std::string_view value) {
  size_t ik_len = key.size() + 8;
  std::string hdr;
  PutVarint32(&hdr, static_cast<uint32_t>(ik_len));
  std::string vhdr;
  PutVarint32(&vhdr, static_cast<uint32_t>(value.size()));
  size_t total = hdr.size() + ik_len + vhdr.size() + value.size();
  char* buf = arena_.Allocate(total);
  char* p = buf;
  std::memcpy(p, hdr.data(), hdr.size()); p += hdr.size();
  std::memcpy(p, key.data(), key.size()); p += key.size();
  uint64_t packed = PackSeqType(seq, type);
  std::memcpy(p, &packed, 8); p += 8;
  std::memcpy(p, vhdr.data(), vhdr.size()); p += vhdr.size();
  std::memcpy(p, value.data(), value.size());
  table_.Insert(buf);
  entries_++;
}

bool MemTable::Get(const LookupKey& key, std::string* value, Status* s) const {
  Table::Iterator it(&table_);
  it.Seek(key.memtable_key().data());
  if (!it.Valid()) return false;
  const char* entry = it.key();
  uint32_t ik_len;
  const char* p = GetVarint32Ptr(entry, entry + 5, &ik_len);
  std::string_view ik(p, ik_len);
  if (ExtractUserKey(ik) != key.user_key()) return false;
  uint64_t packed = DecodeFixed64(p + ik_len - 8);
  if (static_cast<ValueType>(packed & 0xff) == kTypeDeletion) { *s = Status::NotFound(); return true; }
  std::string_view v = GetLengthPrefixedAt(p + ik_len);
  value->assign(v.data(), v.size());
  *s = Status::OK();
  return true;
}

class MemTableIterator : public Iterator {
 public:
  explicit MemTableIterator(const MemTable::Table* table) : it_(table) {}
  bool Valid() const override { return it_.Valid(); }
  void SeekToFirst() override { it_.SeekToFirst(); }
  void Seek(std::string_view target) override {
    tmp_.clear();
    PutVarint32(&tmp_, static_cast<uint32_t>(target.size()));
    tmp_.append(target.data(), target.size());
    it_.Seek(tmp_.data());
  }
  void Next() override { it_.Next(); }
  std::string_view key() const override { return GetLengthPrefixedAt(it_.key()); }
  std::string_view value() const override {
    std::string_view k = GetLengthPrefixedAt(it_.key());
    return GetLengthPrefixedAt(k.data() + k.size());
  }
  Status status() const override { return Status::OK(); }

 private:
  MemTable::Table::Iterator it_;
  std::string tmp_;
};

std::unique_ptr<Iterator> MemTable::NewIterator() const { return std::make_unique<MemTableIterator>(&table_); }

}  // namespace lsm
