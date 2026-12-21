#include "version.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "filename.h"
#include "lsm/coding.h"

namespace lsm {

// ---------------- VersionEdit ----------------

enum Tag : uint32_t { kLogNumber = 1, kNextFile = 2, kLastSeq = 3, kCompactPointer = 4, kDeletedFile = 5, kNewFile = 6 };

void VersionEdit::EncodeTo(std::string* dst) const {
  if (has_log_number_) { PutVarint32(dst, kLogNumber); PutVarint64(dst, log_number_); }
  if (has_next_file_) { PutVarint32(dst, kNextFile); PutVarint64(dst, next_file_); }
  if (has_last_seq_) { PutVarint32(dst, kLastSeq); PutVarint64(dst, last_seq_); }
  for (auto& [level, key] : compact_pointers_) {
    PutVarint32(dst, kCompactPointer); PutVarint32(dst, level); PutLengthPrefixed(dst, key);
  }
  for (auto& [level, number] : deleted_files_) {
    PutVarint32(dst, kDeletedFile); PutVarint32(dst, level); PutVarint64(dst, number);
  }
  for (auto& [level, f] : new_files_) {
    PutVarint32(dst, kNewFile); PutVarint32(dst, level); PutVarint64(dst, f.number); PutVarint64(dst, f.size);
    PutLengthPrefixed(dst, f.smallest); PutLengthPrefixed(dst, f.largest);
  }
}

Status VersionEdit::DecodeFrom(std::string_view in) {
  uint32_t tag;
  while (!in.empty()) {
    if (!GetVarint32(&in, &tag)) return Status::Corruption("VersionEdit: bad tag");
    uint32_t level; uint64_t n; std::string_view s1, s2;
    switch (tag) {
      case kLogNumber: if (!GetVarint64(&in, &n)) return Status::Corruption("VersionEdit: log number"); SetLogNumber(n); break;
      case kNextFile: if (!GetVarint64(&in, &n)) return Status::Corruption("VersionEdit: next file"); SetNextFile(n); break;
      case kLastSeq: if (!GetVarint64(&in, &n)) return Status::Corruption("VersionEdit: last seq"); SetLastSequence(n); break;
      case kCompactPointer:
        if (!GetVarint32(&in, &level) || !GetLengthPrefixed(&in, &s1)) return Status::Corruption("VersionEdit: compact pointer");
        SetCompactPointer(level, std::string(s1));
        break;
      case kDeletedFile:
        if (!GetVarint32(&in, &level) || !GetVarint64(&in, &n)) return Status::Corruption("VersionEdit: deleted file");
        DeleteFile(level, n);
        break;
      case kNewFile: {
        FileMeta f;
        if (!GetVarint32(&in, &level) || !GetVarint64(&in, &f.number) || !GetVarint64(&in, &f.size) ||
            !GetLengthPrefixed(&in, &s1) || !GetLengthPrefixed(&in, &s2))
          return Status::Corruption("VersionEdit: new file");
        f.smallest = std::string(s1); f.largest = std::string(s2);
        AddFile(level, f);
        break;
      }
      default: return Status::Corruption("VersionEdit: unknown tag");
    }
  }
  return Status::OK();
}

// ---------------- Version ----------------

uint64_t Version::NumBytes(int level) const {
  uint64_t n = 0;
  for (auto& f : files_[level]) n += f->size;
  return n;
}

static bool AfterFile(std::string_view ukey, const FileMeta& f) { return ukey > ExtractUserKey(f.largest); }
static bool BeforeFile(std::string_view ukey, const FileMeta& f) { return ukey < ExtractUserKey(f.smallest); }

Status Version::Get(const ReadOptions& ro, const LookupKey& key, std::string* value, TableCache* cache) const {
  std::string_view ukey = key.user_key();
  std::string_view ikey = key.internal_key();
  std::vector<FileMetaPtr> tmp;
  for (int level = 0; level < static_cast<int>(files_.size()); level++) {
    const auto& files = files_[level];
    if (files.empty()) continue;
    tmp.clear();
    if (level == 0) {
      for (auto& f : files) if (!AfterFile(ukey, *f) && !BeforeFile(ukey, *f)) tmp.push_back(f);
      std::sort(tmp.begin(), tmp.end(), [](const FileMetaPtr& a, const FileMetaPtr& b) { return a->number > b->number; });
    } else {
      // Internal-key order, not user-key order: a compaction may split the
      // versions of one user key across two output files, and the version the
      // snapshot needs can be the first entry of the *next* file.
      auto it = std::lower_bound(files.begin(), files.end(), ikey,
                                 [](const FileMetaPtr& f, std::string_view k) { return CompareInternalKey(f->largest, k) < 0; });
      if (it != files.end() && !BeforeFile(ukey, **it)) tmp.push_back(*it);
    }
    for (auto& f : tmp) {
      std::shared_ptr<TableReader> t;
      Status s = cache->Get(f->number, f->size, &t);
      if (!s.ok()) return s;
      bool found; std::string fkey;
      s = t->InternalGet(ro, ikey, ukey, &found, &fkey, value);
      if (!s.ok()) return s;
      if (!found) continue;
      ParsedInternalKey p;
      if (!ParseInternalKey(fkey, &p)) return Status::Corruption("bad internal key in sstable");
      if (p.user_key != ukey) continue;
      return p.type == kTypeValue ? Status::OK() : Status::NotFound();
    }
  }
  return Status::NotFound();
}

namespace {
class LevelIterator : public Iterator {
 public:
  LevelIterator(const ReadOptions& ro, TableCache* cache, std::vector<FileMetaPtr> files)
      : ro_(ro), cache_(cache), files_(std::move(files)) {}
  bool Valid() const override { return it_ && it_->Valid(); }
  void SeekToFirst() override { idx_ = 0; Open(); if (it_) it_->SeekToFirst(); Skip(); }
  void Seek(std::string_view target) override {
    auto it = std::lower_bound(files_.begin(), files_.end(), target,
                               [](const FileMetaPtr& f, std::string_view t) { return CompareInternalKey(f->largest, t) < 0; });
    idx_ = it - files_.begin();
    Open();
    if (it_) it_->Seek(target);
    Skip();
  }
  void Next() override { it_->Next(); Skip(); }
  std::string_view key() const override { return it_->key(); }
  std::string_view value() const override { return it_->value(); }
  Status status() const override { return status_; }

 private:
  void Open() {
    it_.reset();
    if (idx_ < files_.size()) it_ = cache_->NewIterator(ro_, files_[idx_]->number, files_[idx_]->size);
  }
  void Skip() {
    while (it_ && !it_->Valid()) {
      if (!it_->status().ok()) { status_ = it_->status(); it_.reset(); return; }
      idx_++;
      Open();
      if (it_) it_->SeekToFirst();
    }
  }
  ReadOptions ro_;
  TableCache* cache_;
  std::vector<FileMetaPtr> files_;
  size_t idx_ = 0;
  std::unique_ptr<Iterator> it_;
  Status status_;
};
}  // namespace

std::unique_ptr<Iterator> NewLevelIterator(const ReadOptions& ro, TableCache* cache, std::vector<FileMetaPtr> files) {
  return std::make_unique<LevelIterator>(ro, cache, std::move(files));
}

void Version::AddIterators(const ReadOptions& ro, TableCache* cache, std::vector<std::unique_ptr<Iterator>>* out) const {
  for (auto& f : files_[0]) out->push_back(cache->NewIterator(ro, f->number, f->size));
  for (size_t level = 1; level < files_.size(); level++)
    if (!files_[level].empty()) out->push_back(std::make_unique<LevelIterator>(ro, cache, files_[level]));
}

void Version::GetOverlappingInputs(int level, std::string_view smallest, std::string_view largest,
                                   std::vector<FileMetaPtr>* out) const {
  out->clear();
  for (auto& f : files_[level]) {
    if (AfterFile(smallest, *f) || BeforeFile(largest, *f)) continue;
    out->push_back(f);
  }
}

bool Version::OverlapInLevel(int level, std::string_view smallest, std::string_view largest) const {
  for (auto& f : files_[level])
    if (!(AfterFile(smallest, *f) || BeforeFile(largest, *f))) return true;
  return false;
}

// ---------------- Compaction ----------------

bool Compaction::IsTrivialMove() const { return inputs[0].size() == 1 && inputs[1].empty(); }

bool Compaction::IsBaseLevelForKey(std::string_view user_key) {
  const auto& files = input_version->files();
  for (size_t lvl = level + 2; lvl < files.size(); lvl++) {
    const auto& fl = files[lvl];
    while (level_ptrs[lvl] < fl.size()) {
      const FileMeta& f = *fl[level_ptrs[lvl]];
      if (user_key <= ExtractUserKey(f.largest)) {
        if (user_key >= ExtractUserKey(f.smallest)) return false;
        break;
      }
      level_ptrs[lvl]++;
    }
  }
  return true;
}

void Compaction::AddInputDeletions(VersionEdit* e) const {
  for (int w = 0; w < 2; w++)
    for (auto& f : inputs[w]) e->DeleteFile(level + w, f->number);
}

// ---------------- VersionSet ----------------

VersionSet::VersionSet(std::string dbname, const Options& opts, FileSystem* fs, TableCache* cache)
    : dbname_(std::move(dbname)), opts_(opts), fs_(fs),
      current_(std::make_shared<Version>(opts.num_levels)), compact_pointer_(opts.num_levels) {
  all_versions_.push_back(current_);
}

VersionSet::~VersionSet() = default;

uint64_t VersionSet::MaxBytesForLevel(int level) const {
  double r = static_cast<double>(opts_.max_bytes_for_level_base);
  for (int l = 1; l < level; l++) r *= opts_.level_multiplier;
  return static_cast<uint64_t>(r);
}

void VersionSet::Apply(const VersionEdit& edit, Version* v) {
  for (auto& [level, number] : edit.deleted_files_) {
    auto& fl = v->files_[level];
    uint64_t n = number;
    fl.erase(std::remove_if(fl.begin(), fl.end(), [n](const FileMetaPtr& f) { return f->number == n; }), fl.end());
  }
  for (auto& [level, f] : edit.new_files_) v->files_[level].push_back(std::make_shared<FileMeta>(f));
  for (size_t level = 0; level < v->files_.size(); level++) {
    auto& fl = v->files_[level];
    if (level == 0) std::sort(fl.begin(), fl.end(), [](const FileMetaPtr& a, const FileMetaPtr& b) { return a->number < b->number; });
    else std::sort(fl.begin(), fl.end(), [](const FileMetaPtr& a, const FileMetaPtr& b) { return CompareInternalKey(a->smallest, b->smallest) < 0; });
  }
}

void VersionSet::Finalize(Version* v) {
  best_level_ = -1;
  best_score_ = -1;
  for (int level = 0; level < opts_.num_levels - 1; level++) {
    double score;
    if (level == 0) score = static_cast<double>(v->NumFiles(0)) / opts_.l0_compaction_trigger;
    else score = static_cast<double>(v->NumBytes(level)) / static_cast<double>(MaxBytesForLevel(level));
    if (score > best_score_) { best_score_ = score; best_level_ = level; }
  }
}

Status VersionSet::Recover() {
  std::string current;
  if (!fs_->FileExists(CurrentFileName(dbname_))) return Status::NotFound("CURRENT missing");
  Status s = fs_->ReadFileToString(CurrentFileName(dbname_), &current);
  if (!s.ok()) return s;
  if (current.empty() || current.back() != '\n') return Status::Corruption("CURRENT file is malformed (" + std::to_string(current.size()) + " bytes)");
  current.pop_back();
  uint64_t mnum; FileType type;
  if (!ParseFileName(current, &mnum, &type) || type != FileType::kManifest) return Status::Corruption("CURRENT names no manifest: " + current);
  std::string mname = dbname_ + "/" + current;
  if (!fs_->FileExists(mname)) return Status::Corruption("CURRENT points at a missing " + current);
  std::string contents;
  s = fs_->ReadFileToString(mname, &contents);
  if (!s.ok()) return s;

  auto v = std::make_shared<Version>(opts_.num_levels);
  LogReader reader(std::move(contents));
  std::string_view rec;
  bool have_next = false, have_log = false, have_seq = false;
  uint64_t next_file = 0, log_number = 0, last_seq = 0;
  int edits = 0;
  while (reader.ReadRecord(&rec)) {
    VersionEdit e;
    s = e.DecodeFrom(rec);
    if (!s.ok()) return s;
    Apply(e, v.get());
    if (e.has_log_number_) { log_number = e.log_number_; have_log = true; }
    if (e.has_next_file_) { next_file = e.next_file_; have_next = true; }
    if (e.has_last_seq_) { last_seq = e.last_seq_; have_seq = true; }
    for (auto& [level, key] : e.compact_pointers_) compact_pointer_[level] = key;
    edits++;
  }
  if (edits == 0) return Status::Corruption("manifest " + current + " has no readable record (" + reader.last_error() + ")");
  if (!have_next || !have_log || !have_seq) return Status::Corruption("manifest is missing header fields");
  Finalize(v.get());
  current_ = v;
  all_versions_.push_back(v);
  manifest_file_number_ = mnum;
  next_file_number_ = std::max(next_file, mnum + 1);
  log_number_ = log_number;
  last_sequence_ = last_seq;
  return Status::OK();
}

Status VersionSet::WriteSnapshot(LogWriter* log) {
  VersionEdit e;
  for (int level = 0; level < opts_.num_levels; level++) {
    if (!compact_pointer_[level].empty()) e.SetCompactPointer(level, compact_pointer_[level]);
    for (auto& f : current_->files_[level]) e.AddFile(level, *f);
  }
  e.SetLogNumber(log_number_);
  e.SetNextFile(next_file_number_);
  e.SetLastSequence(last_sequence_);
  std::string rec;
  e.EncodeTo(&rec);
  return log->AddRecord(rec);
}

Status VersionSet::SetCurrentFile(uint64_t manifest_number) {
  char buf[64];
  std::snprintf(buf, sizeof(buf), "MANIFEST-%06llu\n", static_cast<unsigned long long>(manifest_number));
  std::string contents(buf);
  std::unique_ptr<WritableFile> f;
  if (opts_.bug_unsafe_current) {
    // BUG (kept for FUZZ_FINDINGS.md): truncate CURRENT in place and rewrite it.
    Status s = fs_->NewWritableFile(CurrentFileName(dbname_), &f);
    if (s.ok()) s = f->Append(contents);
    if (s.ok()) s = f->Close();
    return s;
  }
  std::string tmp = TempFileName(dbname_, manifest_number);
  Status s = fs_->NewWritableFile(tmp, &f);
  if (s.ok()) s = f->Append(contents);
  if (s.ok()) s = f->Sync();
  if (s.ok()) s = f->Close();
  if (s.ok()) s = fs_->RenameFile(tmp, CurrentFileName(dbname_));
  if (s.ok() && !opts_.bug_no_dir_sync) s = fs_->SyncDir(dbname_);
  if (!s.ok()) fs_->DeleteFile(tmp);
  return s;
}

Status VersionSet::LogAndApply(VersionEdit* edit, std::mutex* mu) {
  if (!edit->has_log_number_) edit->SetLogNumber(log_number_);
  auto v = std::make_shared<Version>(*current_);
  Apply(*edit, v.get());
  Finalize(v.get());

  bool new_manifest = false;
  std::string new_manifest_file, snapshot_rec;
  if (!manifest_log_) {
    new_manifest = true;
    manifest_file_number_ = NewFileNumber();
    new_manifest_file = ManifestFileName(dbname_, manifest_file_number_);
    VersionEdit snap;
    for (int level = 0; level < opts_.num_levels; level++) {
      if (!compact_pointer_[level].empty()) snap.SetCompactPointer(level, compact_pointer_[level]);
      for (auto& f : current_->files_[level]) snap.AddFile(level, *f);
    }
    snap.SetLogNumber(log_number_);
    snap.SetNextFile(next_file_number_);
    snap.SetLastSequence(last_sequence_);
    snap.EncodeTo(&snapshot_rec);
  }
  edit->SetNextFile(next_file_number_);
  edit->SetLastSequence(last_sequence_);
  std::string rec;
  edit->EncodeTo(&rec);

  mu->unlock();
  Status s;
  if (new_manifest) {
    std::unique_ptr<WritableFile> f;
    s = fs_->NewWritableFile(new_manifest_file, &f);
    if (s.ok()) {
      manifest_log_ = std::make_unique<LogWriter>(std::move(f));
      s = manifest_log_->AddRecord(snapshot_rec);
    }
  }
  if (s.ok()) s = manifest_log_->AddRecord(rec);
  if (s.ok()) s = manifest_log_->Sync();
  if (s.ok() && new_manifest) {
    if (!opts_.bug_no_dir_sync) s = fs_->SyncDir(dbname_);
    if (s.ok()) s = SetCurrentFile(manifest_file_number_);
  }
  mu->lock();

  if (s.ok()) {
    current_ = v;
    all_versions_.push_back(v);
    log_number_ = edit->log_number_;
    for (auto& [level, key] : edit->compact_pointers_) compact_pointer_[level] = key;
  } else if (new_manifest) {
    manifest_log_.reset();
    fs_->DeleteFile(new_manifest_file);
  }
  return s;
}

std::unique_ptr<Compaction> VersionSet::PickCompaction() {
  if (best_score_ < 1.0 || best_level_ < 0) return nullptr;
  auto c = std::make_unique<Compaction>();
  c->level = best_level_;
  c->input_version = current_;
  c->max_output_file_size = opts_.target_file_size;
  c->level_ptrs.assign(opts_.num_levels, 0);
  const auto& files = current_->files_[c->level];
  if (c->level == 0) {
    c->inputs[0] = files;
  } else {
    FileMetaPtr pick;
    for (auto& f : files) {
      if (compact_pointer_[c->level].empty() || CompareInternalKey(f->largest, compact_pointer_[c->level]) > 0) { pick = f; break; }
    }
    if (!pick) pick = files.front();
    c->inputs[0].push_back(pick);
  }
  SetupOtherInputs(c.get());
  return c;
}

std::unique_ptr<Compaction> VersionSet::CompactAll(int level) {
  if (current_->files_[level].empty()) return nullptr;
  auto c = std::make_unique<Compaction>();
  c->level = level;
  c->input_version = current_;
  c->max_output_file_size = opts_.target_file_size;
  c->level_ptrs.assign(opts_.num_levels, 0);
  c->inputs[0] = current_->files_[level];
  SetupOtherInputs(c.get());
  return c;
}

void VersionSet::SetupOtherInputs(Compaction* c) {
  std::string smallest = c->inputs[0][0]->smallest, largest = c->inputs[0][0]->largest;
  for (auto& f : c->inputs[0]) {
    if (CompareInternalKey(f->smallest, smallest) < 0) smallest = f->smallest;
    if (CompareInternalKey(f->largest, largest) > 0) largest = f->largest;
  }
  if (c->level + 1 < opts_.num_levels)
    current_->GetOverlappingInputs(c->level + 1, ExtractUserKey(smallest), ExtractUserKey(largest), &c->inputs[1]);
  c->edit.SetCompactPointer(c->level, largest);
  compact_pointer_[c->level] = largest;
}

void VersionSet::AddLiveFiles(std::set<uint64_t>* live) {
  all_versions_.erase(std::remove_if(all_versions_.begin(), all_versions_.end(),
                                     [](const std::weak_ptr<Version>& w) { return w.expired(); }),
                      all_versions_.end());
  for (auto& w : all_versions_) {
    auto v = w.lock();
    if (!v) continue;
    for (auto& level : v->files_) for (auto& f : level) live->insert(f->number);
  }
  for (auto& level : current_->files_) for (auto& f : level) live->insert(f->number);
}

std::string VersionSet::LevelSummary() const {
  std::string s = "files[";
  for (int l = 0; l < opts_.num_levels; l++) s += " " + std::to_string(current_->NumFiles(l));
  s += " ] bytes[";
  for (int l = 0; l < opts_.num_levels; l++) s += " " + std::to_string(current_->NumBytes(l) >> 10) + "K";
  return s + " ]";
}

}  // namespace lsm
