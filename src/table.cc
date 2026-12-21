#include "table.h"

#include "bloom.h"
#include "lsm/crc32c.h"
#include "lsm/internal_key.h"

namespace lsm {

// ---------------- builder ----------------

TableBuilder::TableBuilder(const Options& opts, WritableFile* file, RateLimiter* limiter)
    : opts_(opts), file_(file), limiter_(limiter) {}

void TableBuilder::Add(std::string_view key, std::string_view value) {
  if (!status_.ok()) return;
  if (opts_.bloom_bits_per_key > 0) {
    std::string_view uk = ExtractUserKey(key);
    if (filter_hashes_.empty() || uk != ExtractUserKey(last_key_)) filter_hashes_.push_back(Hash64(uk));
  }
  data_block_.Add(key, value);
  last_key_.assign(key.data(), key.size());
  num_entries_++;
  if (data_block_.CurrentSizeEstimate() >= opts_.block_size) FlushDataBlock();
}

void TableBuilder::FlushDataBlock() {
  if (data_block_.empty()) return;
  BlockHandle h;
  status_ = WriteBlock(data_block_.Finish(), &h);
  if (!status_.ok()) return;
  std::string hv;
  h.EncodeTo(&hv);
  index_block_.Add(last_key_, hv);
  data_block_.Reset();
}

Status TableBuilder::WriteBlock(std::string_view contents, BlockHandle* handle) {
  handle->offset = offset_;
  handle->size = contents.size();
  if (limiter_) limiter_->Request(contents.size() + 4);
  Status s = file_->Append(contents);
  if (s.ok()) {
    std::string trailer;
    PutFixed32(&trailer, Crc32c(contents));
    s = file_->Append(trailer);
  }
  if (s.ok()) offset_ += contents.size() + 4;
  return s;
}

Status TableBuilder::Finish() {
  FlushDataBlock();
  if (!status_.ok()) return status_;
  BlockHandle filter_h, index_h;
  std::string filter;
  if (opts_.bloom_bits_per_key > 0) BloomFilter::Create(filter_hashes_, opts_.bloom_bits_per_key, &filter);
  status_ = WriteBlock(filter, &filter_h);
  if (!status_.ok()) return status_;
  status_ = WriteBlock(index_block_.Finish(), &index_h);
  if (!status_.ok()) return status_;
  std::string footer;
  PutFixed64(&footer, filter_h.offset);
  PutFixed64(&footer, filter_h.size);
  PutFixed64(&footer, index_h.offset);
  PutFixed64(&footer, index_h.size);
  PutFixed64(&footer, kTableMagic);
  status_ = file_->Append(footer);
  if (status_.ok()) offset_ += footer.size();
  return status_;
}

// ---------------- reader ----------------

Status TableReader::Open(const Options& opts, std::unique_ptr<RandomAccessFile> file, uint64_t file_number,
                         uint64_t file_size, BlockCache* cache, std::unique_ptr<TableReader>* out) {
  if (file_size < kFooterSize) return Status::Corruption("file too short to be an sstable");
  std::string footer;
  Status s = file->Read(file_size - kFooterSize, kFooterSize, &footer);
  if (!s.ok()) return s;
  if (footer.size() != kFooterSize) return Status::Corruption("truncated sstable footer");
  if (DecodeFixed64(footer.data() + 32) != kTableMagic) return Status::Corruption("bad sstable magic");
  BlockHandle filter_h{DecodeFixed64(footer.data()), DecodeFixed64(footer.data() + 8)};
  BlockHandle index_h{DecodeFixed64(footer.data() + 16), DecodeFixed64(footer.data() + 24)};
  if (index_h.offset + index_h.size + 4 > file_size || filter_h.offset + filter_h.size + 4 > file_size)
    return Status::Corruption("sstable handle out of range");

  std::unique_ptr<TableReader> t(new TableReader());
  t->opts_ = opts;
  t->file_ = std::move(file);
  t->file_number_ = file_number;
  t->cache_ = cache;
  std::shared_ptr<Block> idx;
  s = t->ReadBlockFromFile(index_h, &idx);
  if (!s.ok()) return s;
  t->index_ = std::make_unique<Block>(*idx);
  // filter block: raw bytes, checksum verified like any block
  std::string raw;
  s = t->file_->Read(filter_h.offset, filter_h.size + 4, &raw);
  if (!s.ok()) return s;
  if (raw.size() != filter_h.size + 4) return Status::Corruption("truncated filter block");
  if (opts.verify_checksums && Crc32c(raw.data(), filter_h.size) != DecodeFixed32(raw.data() + filter_h.size))
    return Status::Corruption("filter block checksum mismatch");
  t->filter_ = raw.substr(0, filter_h.size);
  *out = std::move(t);
  return Status::OK();
}

Status TableReader::ReadBlockFromFile(const BlockHandle& h, std::shared_ptr<Block>* out) const {
  std::string raw;
  Status s = file_->Read(h.offset, h.size + 4, &raw);
  if (!s.ok()) return s;
  if (raw.size() != h.size + 4) return Status::Corruption("truncated block");
  if (opts_.verify_checksums && Crc32c(raw.data(), h.size) != DecodeFixed32(raw.data() + h.size))
    return Status::Corruption("block checksum mismatch");
  raw.resize(h.size);
  auto b = std::make_shared<Block>(std::move(raw));
  if (!b->ok()) return Status::Corruption("malformed block");
  *out = std::move(b);
  return Status::OK();
}

Status TableReader::ReadBlock(const BlockHandle& h, bool fill_cache, std::shared_ptr<Block>* out) const {
  if (cache_) {
    *out = cache_->Lookup(file_number_, h.offset);
    if (*out) return Status::OK();
  }
  Status s = ReadBlockFromFile(h, out);
  if (s.ok() && cache_ && fill_cache) cache_->Insert(file_number_, h.offset, *out);
  return s;
}

bool TableReader::KeyMayMatch(std::string_view user_key) const {
  if (filter_.empty()) return true;
  return BloomFilter::MayMatch(Hash64(user_key), filter_);
}

Status TableReader::InternalGet(const ReadOptions& ro, std::string_view internal_key, std::string_view user_key,
                                bool* found, std::string* found_key, std::string* value) const {
  *found = false;
  if (!KeyMayMatch(user_key)) return Status::OK();
  auto idx = index_->NewIterator();
  idx->Seek(internal_key);
  if (!idx->Valid()) return idx->status();
  std::string_view hv = idx->value();
  BlockHandle h;
  if (!h.DecodeFrom(&hv)) return Status::Corruption("bad index entry");
  std::shared_ptr<Block> block;
  Status s = ReadBlock(h, ro.fill_cache, &block);
  if (!s.ok()) return s;
  auto it = block->NewIterator();
  it->Seek(internal_key);
  if (it->Valid()) {
    *found = true;
    found_key->assign(it->key().data(), it->key().size());
    value->assign(it->value().data(), it->value().size());
  }
  return it->status();
}

class TableIterator : public Iterator {
 public:
  TableIterator(const TableReader* t, const ReadOptions& ro) : t_(t), ro_(ro), index_(t->index_->NewIterator()) {}
  bool Valid() const override { return data_ && data_->Valid(); }
  void SeekToFirst() override { index_->SeekToFirst(); InitData(); if (data_) data_->SeekToFirst(); SkipEmpty(); }
  void Seek(std::string_view target) override { index_->Seek(target); InitData(); if (data_) data_->Seek(target); SkipEmpty(); }
  void Next() override { data_->Next(); SkipEmpty(); }
  std::string_view key() const override { return data_->key(); }
  std::string_view value() const override { return data_->value(); }
  Status status() const override {
    if (!status_.ok()) return status_;
    if (!index_->status().ok()) return index_->status();
    if (data_ && !data_->status().ok()) return data_->status();
    return Status::OK();
  }

 private:
  void InitData() {
    data_.reset();
    block_.reset();
    if (!index_->Valid()) return;
    std::string_view hv = index_->value();
    BlockHandle h;
    if (!h.DecodeFrom(&hv)) { status_ = Status::Corruption("bad index entry"); return; }
    Status s = t_->ReadBlock(h, ro_.fill_cache, &block_);
    if (!s.ok()) { status_ = s; return; }
    data_ = block_->NewIterator();
  }
  void SkipEmpty() {
    while (data_ && !data_->Valid()) {
      if (!index_->Valid()) { data_.reset(); return; }
      index_->Next();
      InitData();
      if (data_) data_->SeekToFirst();
    }
  }
  const TableReader* t_;
  ReadOptions ro_;
  std::unique_ptr<Iterator> index_;
  std::shared_ptr<Block> block_;
  std::unique_ptr<Iterator> data_;
  Status status_;
};

std::unique_ptr<Iterator> TableReader::NewIterator(const ReadOptions& ro) const {
  return std::make_unique<TableIterator>(this, ro);
}

}  // namespace lsm
