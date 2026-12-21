#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

#include "lsm/iterator.h"
#include "lsm/options.h"
#include "lsm/status.h"
#include "lsm/write_batch.h"

namespace lsm {

class Snapshot {
 public:
  virtual ~Snapshot() = default;
  virtual uint64_t sequence() const = 0;
};

struct DBStats {
  uint64_t flushes = 0, compactions = 0, trivial_moves = 0;
  uint64_t bytes_flushed = 0, bytes_compacted_in = 0, bytes_compacted_out = 0;
  uint64_t stall_micros = 0;
  uint64_t cache_hits = 0, cache_misses = 0;
  uint64_t compaction_sleep_micros = 0;
  uint64_t recovered_torn_logs = 0;  // WALs whose tail was cut at a bad record on open
  std::string level_summary;
};

class DB {
 public:
  static Status Open(const Options& options, const std::string& name, std::unique_ptr<DB>* db);
  virtual ~DB() = default;

  virtual Status Put(const WriteOptions& wo, std::string_view key, std::string_view value) = 0;
  virtual Status Delete(const WriteOptions& wo, std::string_view key) = 0;
  virtual Status Write(const WriteOptions& wo, WriteBatch* batch) = 0;
  virtual Status Get(const ReadOptions& ro, std::string_view key, std::string* value) = 0;
  virtual std::unique_ptr<Iterator> NewIterator(const ReadOptions& ro) = 0;

  virtual const Snapshot* GetSnapshot() = 0;
  virtual void ReleaseSnapshot(const Snapshot* s) = 0;
  virtual uint64_t LatestSequence() = 0;

  virtual Status Flush() = 0;              // memtable -> L0, durable on return
  virtual Status CompactAll() = 0;         // push everything down level by level
  virtual Status WaitForCompaction() = 0;  // block until no flush/compaction is pending
  virtual DBStats GetStats() = 0;
};

}  // namespace lsm
