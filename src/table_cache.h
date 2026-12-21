#pragma once
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

#include "lsm/env.h"
#include "lsm/options.h"
#include "table.h"

namespace lsm {

// Open TableReaders by file number. Readers stay open until the file is evicted
// (deleted); the file count of a DB is small enough that no cap is needed.
class TableCache {
 public:
  TableCache(std::string dbname, const Options& opts, FileSystem* fs, BlockCache* cache)
      : dbname_(std::move(dbname)), opts_(opts), fs_(fs), cache_(cache) {}
  Status Get(uint64_t number, uint64_t size, std::shared_ptr<TableReader>* out);
  std::unique_ptr<Iterator> NewIterator(const ReadOptions& ro, uint64_t number, uint64_t size);
  void Evict(uint64_t number);

 private:
  std::string dbname_;
  Options opts_;
  FileSystem* fs_;
  BlockCache* cache_;
  std::mutex mu_;
  std::unordered_map<uint64_t, std::shared_ptr<TableReader>> map_;
};

}  // namespace lsm
