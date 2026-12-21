#include "block.h"

#include "lsm/internal_key.h"

namespace lsm {

void BlockBuilder::Add(std::string_view key, std::string_view value) {
  offsets_.push_back(static_cast<uint32_t>(buf_.size()));
  PutLengthPrefixed(&buf_, key);
  PutLengthPrefixed(&buf_, value);
}

std::string_view BlockBuilder::Finish() {
  if (!finished_) {
    for (uint32_t o : offsets_) PutFixed32(&buf_, o);
    PutFixed32(&buf_, static_cast<uint32_t>(offsets_.size()));
    finished_ = true;
  }
  return buf_;
}

Block::Block(std::string contents) : data_(std::move(contents)) {
  if (data_.size() < 4) return;
  n_ = DecodeFixed32(data_.data() + data_.size() - 4);
  if (static_cast<size_t>(n_) * 4 + 4 > data_.size()) { n_ = 0; return; }
  offsets_start_ = data_.size() - 4 - static_cast<size_t>(n_) * 4;
  ok_ = true;
}

class BlockIter : public Iterator {
 public:
  explicit BlockIter(const Block* b) : b_(b) {}
  bool Valid() const override { return idx_ < b_->n_; }
  void SeekToFirst() override { idx_ = 0; Parse(); }
  void Seek(std::string_view target) override {
    // first entry with key >= target
    uint32_t lo = 0, hi = b_->n_;
    while (lo < hi) {
      uint32_t mid = lo + (hi - lo) / 2;
      if (CompareInternalKey(KeyAt(mid), target) < 0) lo = mid + 1; else hi = mid;
    }
    idx_ = lo;
    Parse();
  }
  void Next() override { idx_++; Parse(); }
  std::string_view key() const override { return key_; }
  std::string_view value() const override { return value_; }
  Status status() const override { return status_; }

 private:
  uint32_t OffsetOf(uint32_t i) const { return DecodeFixed32(b_->data_.data() + b_->offsets_start_ + i * 4); }
  std::string_view KeyAt(uint32_t i) const {
    std::string_view in(b_->data_.data() + OffsetOf(i), b_->offsets_start_ - OffsetOf(i));
    std::string_view k;
    GetLengthPrefixed(&in, &k);
    return k;
  }
  void Parse() {
    if (!Valid()) return;
    uint32_t off = OffsetOf(idx_);
    if (off >= b_->offsets_start_) { status_ = Status::Corruption("bad block offset"); idx_ = b_->n_; return; }
    std::string_view in(b_->data_.data() + off, b_->offsets_start_ - off);
    if (!GetLengthPrefixed(&in, &key_) || !GetLengthPrefixed(&in, &value_)) {
      status_ = Status::Corruption("bad block entry");
      idx_ = b_->n_;
    }
  }
  const Block* b_;
  uint32_t idx_ = 0;
  std::string_view key_, value_;
  Status status_;
};

std::unique_ptr<Iterator> Block::NewIterator() const { return std::make_unique<BlockIter>(this); }

}  // namespace lsm
