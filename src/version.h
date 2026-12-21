#pragma once
// Version = the set of live SST files per level. VersionSet owns the current
// Version, the MANIFEST log of VersionEdits, file-number allocation and the
// last sequence number, and picks compactions.
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include "log.h"
#include "lsm/env.h"
#include "lsm/internal_key.h"
#include "lsm/iterator.h"
#include "lsm/options.h"
#include "table_cache.h"

namespace lsm {

struct FileMeta {
  uint64_t number = 0;
  uint64_t size = 0;
  std::string smallest, largest;  // internal keys
};
using FileMetaPtr = std::shared_ptr<FileMeta>;

class VersionEdit {
 public:
  void SetLogNumber(uint64_t n) { has_log_number_ = true; log_number_ = n; }
  void SetNextFile(uint64_t n) { has_next_file_ = true; next_file_ = n; }
  void SetLastSequence(uint64_t s) { has_last_seq_ = true; last_seq_ = s; }
  void SetCompactPointer(int level, std::string key) { compact_pointers_.emplace_back(level, std::move(key)); }
  void AddFile(int level, const FileMeta& f) { new_files_.emplace_back(level, f); }
  void DeleteFile(int level, uint64_t number) { deleted_files_.insert({level, number}); }
  void EncodeTo(std::string* dst) const;
  Status DecodeFrom(std::string_view src);

  bool has_log_number_ = false, has_next_file_ = false, has_last_seq_ = false;
  uint64_t log_number_ = 0, next_file_ = 0, last_seq_ = 0;
  std::vector<std::pair<int, std::string>> compact_pointers_;
  std::set<std::pair<int, uint64_t>> deleted_files_;
  std::vector<std::pair<int, FileMeta>> new_files_;
};

class Version {
 public:
  explicit Version(int levels) : files_(levels) {}
  // Lookup across levels; returns NotFound for a tombstone or an absent key.
  Status Get(const ReadOptions& ro, const LookupKey& key, std::string* value, TableCache* cache) const;
  void AddIterators(const ReadOptions& ro, TableCache* cache, std::vector<std::unique_ptr<Iterator>>* out) const;
  void GetOverlappingInputs(int level, std::string_view smallest_ukey, std::string_view largest_ukey,
                            std::vector<FileMetaPtr>* out) const;
  bool OverlapInLevel(int level, std::string_view smallest_ukey, std::string_view largest_ukey) const;
  int NumFiles(int level) const { return static_cast<int>(files_[level].size()); }
  uint64_t NumBytes(int level) const;
  const std::vector<std::vector<FileMetaPtr>>& files() const { return files_; }

 private:
  friend class VersionSet;
  std::vector<std::vector<FileMetaPtr>> files_;  // L0 sorted by number asc; others by smallest key
};
using VersionPtr = std::shared_ptr<Version>;

// Concatenating iterator over the sorted, non-overlapping files of one level.
std::unique_ptr<Iterator> NewLevelIterator(const ReadOptions& ro, TableCache* cache, std::vector<FileMetaPtr> files);

struct Compaction {
  int level = 0;
  std::vector<FileMetaPtr> inputs[2];  // level, level+1
  VersionPtr input_version;
  VersionEdit edit;
  uint64_t max_output_file_size = 0;
  // state for IsBaseLevelForKey
  std::vector<size_t> level_ptrs;
  bool IsTrivialMove() const;
  // true if no level below level+1 holds the key, so a tombstone can be dropped
  bool IsBaseLevelForKey(std::string_view user_key);
  void AddInputDeletions(VersionEdit* e) const;
};

class VersionSet {
 public:
  VersionSet(std::string dbname, const Options& opts, FileSystem* fs, TableCache* cache);
  ~VersionSet();

  // Load CURRENT/MANIFEST. Returns NotFound if there is no CURRENT.
  Status Recover();
  // Apply an edit, persist it to the MANIFEST (creating a fresh MANIFEST +
  // CURRENT swap on the first call after open), install the new Version.
  // mu is held on entry and exit; released during IO.
  Status LogAndApply(VersionEdit* edit, std::mutex* mu);

  VersionPtr current() const { return current_; }
  uint64_t NewFileNumber() { return next_file_number_++; }
  void MarkFileNumberUsed(uint64_t n) { if (next_file_number_ <= n) next_file_number_ = n + 1; }
  uint64_t NextFileNumber() const { return next_file_number_; }
  uint64_t LastSequence() const { return last_sequence_; }
  void SetLastSequence(uint64_t s) { last_sequence_ = s; }
  uint64_t LogNumber() const { return log_number_; }
  uint64_t ManifestFileNumber() const { return manifest_file_number_; }
  int NumLevelFiles(int level) const { return current_->NumFiles(level); }
  uint64_t NumLevelBytes(int level) const { return current_->NumBytes(level); }
  double MaxScore() const { return best_score_; }
  int BestLevel() const { return best_level_; }
  bool NeedsCompaction() const { return best_score_ >= 1.0; }
  std::unique_ptr<Compaction> PickCompaction();
  std::unique_ptr<Compaction> CompactAll(int level);  // every file of level and its overlap in level+1
  void AddLiveFiles(std::set<uint64_t>* live);  // across every Version still referenced
  std::string LevelSummary() const;
  uint64_t MaxBytesForLevel(int level) const;
  Status SetCurrentFile(uint64_t manifest_number);  // tmp + fsync + rename + SyncDir

 private:
  Status WriteSnapshot(LogWriter* log);
  void Apply(const VersionEdit& edit, Version* v);
  void Finalize(Version* v);
  void SetupOtherInputs(Compaction* c);

  std::string dbname_;
  Options opts_;
  FileSystem* fs_;
  VersionPtr current_;
  std::vector<std::weak_ptr<Version>> all_versions_;
  uint64_t next_file_number_ = 2;
  uint64_t manifest_file_number_ = 0;
  uint64_t last_sequence_ = 0;
  uint64_t log_number_ = 0;
  std::unique_ptr<LogWriter> manifest_log_;
  std::vector<std::string> compact_pointer_;
  double best_score_ = 0;
  int best_level_ = -1;
};

}  // namespace lsm
