#pragma once
// In-memory filesystem that models what a power cut does to data that was not
// fsync'ed. Three things are tracked separately, as on a real journaling FS:
//   1. file data      - bytes beyond the last Sync() may be truncated, lost
//                       page-wise (write-back reordering) or replaced by garbage;
//   2. file metadata  - the durable size is the synced size (truncate-on-create
//                       of an existing name is itself a directory op, see 3);
//   3. directory      - create / rename / delete are only durable after SyncDir();
//                       at a crash any prefix of the pending ops may have reached
//                       the journal, and ops on distinct names may land out of order.
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <set>
#include <string>
#include <vector>

#include "lsm/env.h"

namespace lsm {

class MockFileSystem : public FileSystem {
 public:
  struct CrashModel {
    double keep_all_prob = 0.25;     // unsynced tail fully reached the disk anyway
    double page_loss_prob = 0.35;    // a page inside the kept tail did not make it (zeros/garbage)
    double dir_op_drop_prob = 0.2;   // a pending directory op inside the kept prefix is lost
    size_t page_size = 512;
  };
  struct Stats {
    uint64_t appends = 0, file_syncs = 0, dir_syncs = 0, creates = 0, deletes = 0, renames = 0;
    uint64_t crashes = 0, files_lost = 0, bytes_truncated = 0, pages_damaged = 0, dir_ops_dropped = 0;
  };

  MockFileSystem() = default;

  // FileSystem
  Status NewWritableFile(const std::string& fname, std::unique_ptr<WritableFile>* result) override;
  Status NewRandomAccessFile(const std::string& fname, std::unique_ptr<RandomAccessFile>* result) override;
  Status CreateDir(const std::string& dir) override;
  Status GetChildren(const std::string& dir, std::vector<std::string>* names) override;
  Status DeleteFile(const std::string& fname) override;
  Status RenameFile(const std::string& src, const std::string& dst) override;
  Status SyncDir(const std::string& dir) override;
  bool FileExists(const std::string& fname) override;
  Status GetFileSize(const std::string& fname, uint64_t* size) override;

  // Crash control. Every mutating call (append, sync, create, delete, rename,
  // syncdir) counts as one op; the n-th op after SetCrashAfterOps(n) is the
  // power cut: from then on every call fails with IOError until ApplyCrash().
  void SetCrashAfterOps(uint64_t n);
  void CrashNow();
  bool crashed() const;
  uint64_t op_count() const;
  // Settle the on-disk state after the cut, using the model above, and come back up.
  void ApplyCrash(std::mt19937_64& rng);
  void set_crash_model(const CrashModel& m) { model_ = m; }
  Stats stats() const;
  std::string DebugListing();

  // test hooks
  std::string ReadAll(const std::string& fname);
  uint64_t SyncedSize(const std::string& fname);

 private:
  friend class MockWritableFile;
  friend class MockRandomAccessFile;
  struct Inode {
    std::string data;
    uint64_t synced_len = 0;
  };
  struct DirOp {
    enum Kind { kCreate, kDelete, kRename } kind;
    std::string a, b;
    std::shared_ptr<Inode> inode;
  };
  static std::string DirOf(const std::string& path);
  bool Tick();  // true if this op is the crash op (caller must mark crashed_ after applying partial effect)

  mutable std::mutex mu_;
  std::map<std::string, std::shared_ptr<Inode>> live_;
  std::map<std::string, std::shared_ptr<Inode>> durable_;
  std::vector<DirOp> pending_;
  std::set<std::string> dirs_;
  bool crashed_ = false;
  uint64_t crash_after_ = 0;
  uint64_t ops_ = 0;
  CrashModel model_;
  Stats stats_;
};

}  // namespace lsm
