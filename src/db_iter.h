#pragma once
#include <memory>
#include <string>
#include <vector>

#include "lsm/iterator.h"

namespace lsm {

// Turns a merged internal-key stream into a user-key stream as of `seq`:
// newest visible version per key, tombstones hidden.
class DBIter : public Iterator {
 public:
  DBIter(std::unique_ptr<Iterator> it, uint64_t seq, std::vector<std::shared_ptr<void>> holders)
      : it_(std::move(it)), seq_(seq), holders_(std::move(holders)) {}
  bool Valid() const override { return valid_; }
  void SeekToFirst() override;
  void Seek(std::string_view target) override;
  void Next() override;
  std::string_view key() const override { return saved_key_; }
  std::string_view value() const override { return it_->value(); }
  Status status() const override { return status_.ok() ? it_->status() : status_; }

 private:
  void FindNextUserEntry(bool skipping);
  std::unique_ptr<Iterator> it_;
  uint64_t seq_;
  std::vector<std::shared_ptr<void>> holders_;  // memtables + version kept alive
  std::string saved_key_;
  bool valid_ = false;
  Status status_;
};

}  // namespace lsm
