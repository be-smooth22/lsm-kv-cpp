#include "merging_iterator.h"

#include "lsm/internal_key.h"

namespace lsm {

namespace {
class MergingIterator : public Iterator {
 public:
  explicit MergingIterator(std::vector<std::unique_ptr<Iterator>> c) : children_(std::move(c)) {}
  bool Valid() const override { return current_ >= 0; }
  void SeekToFirst() override { for (auto& c : children_) c->SeekToFirst(); FindSmallest(); }
  void Seek(std::string_view target) override { for (auto& c : children_) c->Seek(target); FindSmallest(); }
  void Next() override { children_[current_]->Next(); FindSmallest(); }
  std::string_view key() const override { return children_[current_]->key(); }
  std::string_view value() const override { return children_[current_]->value(); }
  Status status() const override {
    for (auto& c : children_) { Status s = c->status(); if (!s.ok()) return s; }
    return Status::OK();
  }

 private:
  void FindSmallest() {
    current_ = -1;
    for (size_t i = 0; i < children_.size(); i++) {
      if (!children_[i]->Valid()) continue;
      if (current_ < 0 || CompareInternalKey(children_[i]->key(), children_[current_]->key()) < 0) current_ = static_cast<int>(i);
    }
  }
  std::vector<std::unique_ptr<Iterator>> children_;
  int current_ = -1;
};
}  // namespace

std::unique_ptr<Iterator> NewMergingIterator(std::vector<std::unique_ptr<Iterator>> children) {
  return std::make_unique<MergingIterator>(std::move(children));
}

}  // namespace lsm
