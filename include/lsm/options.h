#pragma once
#include <cstddef>
#include <cstdint>

namespace lsm {

class FileSystem;
class Snapshot;

struct Options {
  FileSystem* fs = nullptr;              // nullptr = DefaultFileSystem()
  bool create_if_missing = true;
  bool verify_checksums = true;

  size_t write_buffer_size = 4 << 20;    // memtable size before it is flushed to L0
  int l0_compaction_trigger = 4;         // L0 file count that triggers L0 -> L1
  int l0_slowdown_trigger = 8;           // writers sleep 1ms per write
  int l0_stop_trigger = 12;              // writers block
  uint64_t target_file_size = 2 << 20;   // SST output size
  uint64_t max_bytes_for_level_base = 10 << 20;  // L1 size; each next level x level_multiplier
  double level_multiplier = 10.0;
  int num_levels = 7;

  size_t block_size = 4096;              // uncompressed data block target
  size_t block_cache_bytes = 8 << 20;    // LRU block cache (0 = disabled)
  int bloom_bits_per_key = 10;           // 0 = no filter
  uint64_t compaction_rate_bytes_per_sec = 0;  // 0 = unlimited; applies to flush + compaction output
  bool sync_compaction = false;          // run flush/compaction inline in the writer thread (deterministic; used by the fuzzer)

  // Deliberate bugs kept behind flags so FUZZ_FINDINGS.md stays reproducible.
  bool bug_no_wal_sync = false;          // ack WriteOptions::sync writes after write(2), without fsync
  bool bug_no_dir_sync = false;          // fsync new files but never their directory entry
  bool bug_unsafe_current = false;       // rewrite CURRENT in place instead of tmp + fsync + rename
};

struct WriteOptions {
  bool sync = false;  // fsync the WAL before acknowledging
};

struct ReadOptions {
  const Snapshot* snapshot = nullptr;
  bool fill_cache = true;
};

}  // namespace lsm
