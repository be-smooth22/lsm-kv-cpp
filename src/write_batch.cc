#include "lsm/write_batch.h"

#include "lsm/coding.h"
#include "lsm/internal_key.h"
#include "memtable.h"

namespace lsm {

static constexpr size_t kHeader = 12;

void WriteBatch::Clear() { rep_.clear(); rep_.resize(kHeader, '\0'); }
uint32_t WriteBatch::Count() const { return DecodeFixed32(rep_.data() + 8); }
void WriteBatch::SetCount(uint32_t n) { char b[4]; std::memcpy(b, &n, 4); rep_.replace(8, 4, b, 4); }
void WriteBatch::SetSequence(WriteBatch* b, uint64_t seq) { char x[8]; std::memcpy(x, &seq, 8); b->rep_.replace(0, 8, x, 8); }
uint64_t WriteBatch::Sequence(const WriteBatch& b) { return DecodeFixed64(b.rep_.data()); }

void WriteBatch::Put(std::string_view key, std::string_view value) {
  SetCount(Count() + 1);
  rep_.push_back(static_cast<char>(kTypeValue));
  PutLengthPrefixed(&rep_, key);
  PutLengthPrefixed(&rep_, value);
}

void WriteBatch::Delete(std::string_view key) {
  SetCount(Count() + 1);
  rep_.push_back(static_cast<char>(kTypeDeletion));
  PutLengthPrefixed(&rep_, key);
}

void WriteBatch::Append(WriteBatch* dst, const WriteBatch& src) {
  dst->SetCount(dst->Count() + src.Count());
  dst->rep_.append(src.rep_.data() + kHeader, src.rep_.size() - kHeader);
}

void WriteBatch::SetContents(WriteBatch* b, std::string_view contents) { b->rep_.assign(contents.data(), contents.size()); }

Status WriteBatch::Iterate(Handler* h) const {
  std::string_view in(rep_);
  if (in.size() < kHeader) return Status::Corruption("malformed WriteBatch (too small)");
  in.remove_prefix(kHeader);
  uint32_t found = 0;
  while (!in.empty()) {
    found++;
    char tag = in[0];
    in.remove_prefix(1);
    std::string_view key, value;
    switch (tag) {
      case kTypeValue:
        if (GetLengthPrefixed(&in, &key) && GetLengthPrefixed(&in, &value)) h->Put(key, value);
        else return Status::Corruption("bad WriteBatch Put");
        break;
      case kTypeDeletion:
        if (GetLengthPrefixed(&in, &key)) h->Delete(key);
        else return Status::Corruption("bad WriteBatch Delete");
        break;
      default:
        return Status::Corruption("unknown WriteBatch tag");
    }
  }
  if (found != Count()) return Status::Corruption("WriteBatch has wrong count");
  return Status::OK();
}

namespace {
class MemTableInserter : public WriteBatch::Handler {
 public:
  uint64_t seq;
  MemTable* mem;
  void Put(std::string_view k, std::string_view v) override { mem->Add(seq++, kTypeValue, k, v); }
  void Delete(std::string_view k) override { mem->Add(seq++, kTypeDeletion, k, ""); }
};
}  // namespace

Status WriteBatch::InsertInto(const WriteBatch& b, MemTable* mem) {
  MemTableInserter ins;
  ins.seq = Sequence(b);
  ins.mem = mem;
  return b.Iterate(&ins);
}

}  // namespace lsm
