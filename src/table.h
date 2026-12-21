#pragma once
// SSTable: [data block + crc]* [filter block + crc] [index block + crc] [footer]
// index entry: key = last internal key of the data block, value = BlockHandle.
// footer (fixed 40 bytes): filter handle (2 x fixed64), index handle (2 x fixed64), magic.
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "block.h"
#include "block_cache.h"
#include "lsm/env.h"
#include "lsm/iterator.h"
#include "lsm/options.h"
#include "rate_limiter.h"

namespace lsm {

constexpr uint64_t kTableMagic = 0x4c534d4b562d5353ull;  // "LSMKV-SS"
constexpr size_t kFooterSize = 40;

class TableBuilder {
 public:
  TableBuilder(const Options& opts, WritableFile* file, RateLimiter* limiter);
  void Add(std::string_view internal_key, std::string_view value);  // keys must arrive sorted
  Status Finish();
  uint64_t FileSize() const { return offset_; }
  uint64_t NumEntries() const { return num_entries_; }
  Status status() const { return status_; }

 private:
  void FlushDataBlock();
  Status WriteBlock(std::string_view contents, BlockHandle* handle);
  Options opts_;
  WritableFile* file_;
  RateLimiter* limiter_;
  BlockBuilder data_block_, index_block_;
  std::vector<uint64_t> filter_hashes_;
  std::string last_key_;
  uint64_t offset_ = 0;
  uint64_t num_entries_ = 0;
  Status status_;
};

class TableReader {
 public:
  static Status Open(const Options& opts, std::unique_ptr<RandomAccessFile> file, uint64_t file_number,
                     uint64_t file_size, BlockCache* cache, std::unique_ptr<TableReader>* out);
  std::unique_ptr<Iterator> NewIterator(const ReadOptions& ro) const;
  // Positions on the first entry >= internal_key (across blocks). *found is false
  // if the filter rejects the user key or no such entry exists.
  Status InternalGet(const ReadOptions& ro, std::string_view internal_key, std::string_view user_key,
                     bool* found, std::string* found_key, std::string* value) const;
  bool KeyMayMatch(std::string_view user_key) const;
  uint64_t file_number() const { return file_number_; }
  uint64_t num_data_blocks() const { return index_->NumEntries(); }

 private:
  friend class TableIterator;
  TableReader() = default;
  Status ReadBlock(const BlockHandle& h, bool fill_cache, std::shared_ptr<Block>* out) const;
  Status ReadBlockFromFile(const BlockHandle& h, std::shared_ptr<Block>* out) const;
  Options opts_;
  std::unique_ptr<RandomAccessFile> file_;
  uint64_t file_number_ = 0;
  BlockCache* cache_ = nullptr;
  std::unique_ptr<Block> index_;
  std::string filter_;
};

}  // namespace lsm
