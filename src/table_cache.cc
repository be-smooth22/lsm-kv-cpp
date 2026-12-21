#include "table_cache.h"

#include "filename.h"

namespace lsm {

namespace {
// Keeps the reader alive for as long as the iterator lives.
class OwningIterator : public Iterator {
 public:
  OwningIterator(std::shared_ptr<TableReader> t, std::unique_ptr<Iterator> it) : t_(std::move(t)), it_(std::move(it)) {}
  bool Valid() const override { return it_->Valid(); }
  void SeekToFirst() override { it_->SeekToFirst(); }
  void Seek(std::string_view target) override { it_->Seek(target); }
  void Next() override { it_->Next(); }
  std::string_view key() const override { return it_->key(); }
  std::string_view value() const override { return it_->value(); }
  Status status() const override { return it_->status(); }

 private:
  std::shared_ptr<TableReader> t_;
  std::unique_ptr<Iterator> it_;
};

class ErrorIterator : public Iterator {
 public:
  explicit ErrorIterator(Status s) : s_(std::move(s)) {}
  bool Valid() const override { return false; }
  void SeekToFirst() override {}
  void Seek(std::string_view) override {}
  void Next() override {}
  std::string_view key() const override { return {}; }
  std::string_view value() const override { return {}; }
  Status status() const override { return s_; }

 private:
  Status s_;
};
}  // namespace

Status TableCache::Get(uint64_t number, uint64_t size, std::shared_ptr<TableReader>* out) {
  {
    std::lock_guard<std::mutex> l(mu_);
    auto it = map_.find(number);
    if (it != map_.end()) { *out = it->second; return Status::OK(); }
  }
  std::unique_ptr<RandomAccessFile> f;
  Status s = fs_->NewRandomAccessFile(TableFileName(dbname_, number), &f);
  if (!s.ok()) return s;
  std::unique_ptr<TableReader> t;
  s = TableReader::Open(opts_, std::move(f), number, size, cache_, &t);
  if (!s.ok()) return s;
  std::lock_guard<std::mutex> l(mu_);
  auto& slot = map_[number];
  if (!slot) slot = std::move(t);
  *out = slot;
  return Status::OK();
}

std::unique_ptr<Iterator> TableCache::NewIterator(const ReadOptions& ro, uint64_t number, uint64_t size) {
  std::shared_ptr<TableReader> t;
  Status s = Get(number, size, &t);
  if (!s.ok()) return std::make_unique<ErrorIterator>(s);
  return std::make_unique<OwningIterator>(t, t->NewIterator(ro));
}

void TableCache::Evict(uint64_t number) {
  std::lock_guard<std::mutex> l(mu_);
  map_.erase(number);
}

}  // namespace lsm
