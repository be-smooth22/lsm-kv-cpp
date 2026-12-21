#include "lsm/mock_fs.h"

#include <algorithm>
#include <sstream>

namespace lsm {

namespace {
const char* kCrashMsg = "simulated power cut";
}

class MockWritableFile : public WritableFile {
 public:
  MockWritableFile(MockFileSystem* fs, std::shared_ptr<MockFileSystem::Inode> ino) : fs_(fs), ino_(std::move(ino)) {}
  Status Append(std::string_view data) override {
    std::lock_guard<std::mutex> l(fs_->mu_);
    if (fs_->crashed_) return Status::IOError(kCrashMsg);
    ino_->data.append(data);  // the bytes are "in flight": only Sync makes them durable
    fs_->stats_.appends++;
    if (fs_->Tick()) { fs_->crashed_ = true; return Status::IOError(kCrashMsg); }
    return Status::OK();
  }
  Status Flush() override {
    std::lock_guard<std::mutex> l(fs_->mu_);
    return fs_->crashed_ ? Status::IOError(kCrashMsg) : Status::OK();
  }
  Status Sync() override {
    std::lock_guard<std::mutex> l(fs_->mu_);
    if (fs_->crashed_) return Status::IOError(kCrashMsg);
    if (fs_->Tick()) { fs_->crashed_ = true; return Status::IOError(kCrashMsg); }
    ino_->synced_len = ino_->data.size();
    fs_->stats_.file_syncs++;
    return Status::OK();
  }
  Status Close() override { return Flush(); }

 private:
  MockFileSystem* fs_;
  std::shared_ptr<MockFileSystem::Inode> ino_;
};

class MockRandomAccessFile : public RandomAccessFile {
 public:
  MockRandomAccessFile(MockFileSystem* fs, std::shared_ptr<MockFileSystem::Inode> ino) : fs_(fs), ino_(std::move(ino)) {}
  Status Read(uint64_t offset, size_t n, std::string* out) const override {
    std::lock_guard<std::mutex> l(fs_->mu_);
    if (fs_->crashed_) return Status::IOError(kCrashMsg);
    out->clear();
    if (offset >= ino_->data.size()) return Status::OK();
    out->assign(ino_->data, offset, n);
    return Status::OK();
  }
  uint64_t Size() const override {
    std::lock_guard<std::mutex> l(fs_->mu_);
    return ino_->data.size();
  }

 private:
  MockFileSystem* fs_;
  std::shared_ptr<MockFileSystem::Inode> ino_;
};

std::string MockFileSystem::DirOf(const std::string& path) {
  auto p = path.rfind('/');
  return p == std::string::npos ? "" : path.substr(0, p);
}

bool MockFileSystem::Tick() {
  ops_++;
  return crash_after_ != 0 && ops_ >= crash_after_;
}

Status MockFileSystem::NewWritableFile(const std::string& fname, std::unique_ptr<WritableFile>* result) {
  std::lock_guard<std::mutex> l(mu_);
  if (crashed_) return Status::IOError(kCrashMsg);
  auto ino = std::make_shared<Inode>();
  live_[fname] = ino;  // create/truncate replaces the directory entry with a fresh inode
  pending_.push_back({DirOp::kCreate, fname, "", ino});
  stats_.creates++;
  *result = std::make_unique<MockWritableFile>(this, ino);
  if (Tick()) { crashed_ = true; return Status::IOError(kCrashMsg); }
  return Status::OK();
}

Status MockFileSystem::NewRandomAccessFile(const std::string& fname, std::unique_ptr<RandomAccessFile>* result) {
  std::lock_guard<std::mutex> l(mu_);
  if (crashed_) return Status::IOError(kCrashMsg);
  auto it = live_.find(fname);
  if (it == live_.end()) return Status::IOError("open " + fname + ": No such file");
  *result = std::make_unique<MockRandomAccessFile>(this, it->second);
  return Status::OK();
}

Status MockFileSystem::CreateDir(const std::string& dir) {
  std::lock_guard<std::mutex> l(mu_);
  if (crashed_) return Status::IOError(kCrashMsg);
  dirs_.insert(dir);
  return Status::OK();
}

Status MockFileSystem::GetChildren(const std::string& dir, std::vector<std::string>* names) {
  std::lock_guard<std::mutex> l(mu_);
  if (crashed_) return Status::IOError(kCrashMsg);
  names->clear();
  std::string prefix = dir + "/";
  for (auto& [name, ino] : live_) {
    if (name.compare(0, prefix.size(), prefix) == 0 && name.find('/', prefix.size()) == std::string::npos)
      names->push_back(name.substr(prefix.size()));
  }
  return Status::OK();
}

Status MockFileSystem::DeleteFile(const std::string& fname) {
  std::lock_guard<std::mutex> l(mu_);
  if (crashed_) return Status::IOError(kCrashMsg);
  auto it = live_.find(fname);
  if (it == live_.end()) return Status::IOError("unlink " + fname + ": No such file");
  live_.erase(it);
  pending_.push_back({DirOp::kDelete, fname, "", nullptr});
  stats_.deletes++;
  if (Tick()) { crashed_ = true; return Status::IOError(kCrashMsg); }
  return Status::OK();
}

Status MockFileSystem::RenameFile(const std::string& src, const std::string& dst) {
  std::lock_guard<std::mutex> l(mu_);
  if (crashed_) return Status::IOError(kCrashMsg);
  auto it = live_.find(src);
  if (it == live_.end()) return Status::IOError("rename " + src + ": No such file");
  live_[dst] = it->second;
  live_.erase(it);
  pending_.push_back({DirOp::kRename, src, dst, nullptr});
  stats_.renames++;
  if (Tick()) { crashed_ = true; return Status::IOError(kCrashMsg); }
  return Status::OK();
}

Status MockFileSystem::SyncDir(const std::string& dir) {
  std::lock_guard<std::mutex> l(mu_);
  if (crashed_) return Status::IOError(kCrashMsg);
  if (Tick()) { crashed_ = true; return Status::IOError(kCrashMsg); }
  std::vector<DirOp> rest;
  for (auto& op : pending_) {
    if (DirOf(op.a) != dir) { rest.push_back(op); continue; }
    switch (op.kind) {
      case DirOp::kCreate: durable_[op.a] = op.inode; break;
      case DirOp::kDelete: durable_.erase(op.a); break;
      case DirOp::kRename: {
        auto s = durable_.find(op.a);
        if (s != durable_.end()) { durable_[op.b] = s->second; durable_.erase(s); }
        break;
      }
    }
  }
  pending_.swap(rest);
  stats_.dir_syncs++;
  return Status::OK();
}

bool MockFileSystem::FileExists(const std::string& fname) {
  std::lock_guard<std::mutex> l(mu_);
  return live_.count(fname) > 0;
}

Status MockFileSystem::GetFileSize(const std::string& fname, uint64_t* size) {
  std::lock_guard<std::mutex> l(mu_);
  if (crashed_) return Status::IOError(kCrashMsg);
  auto it = live_.find(fname);
  if (it == live_.end()) return Status::IOError("stat " + fname + ": No such file");
  *size = it->second->data.size();
  return Status::OK();
}

void MockFileSystem::SetCrashAfterOps(uint64_t n) {
  std::lock_guard<std::mutex> l(mu_);
  ops_ = 0;
  crash_after_ = n;
}

void MockFileSystem::CrashNow() {
  std::lock_guard<std::mutex> l(mu_);
  crashed_ = true;
}

bool MockFileSystem::crashed() const {
  std::lock_guard<std::mutex> l(mu_);
  return crashed_;
}

uint64_t MockFileSystem::op_count() const {
  std::lock_guard<std::mutex> l(mu_);
  return ops_;
}

MockFileSystem::Stats MockFileSystem::stats() const {
  std::lock_guard<std::mutex> l(mu_);
  return stats_;
}

void MockFileSystem::ApplyCrash(std::mt19937_64& rng) {
  std::lock_guard<std::mutex> l(mu_);
  std::uniform_real_distribution<double> U(0.0, 1.0);
  stats_.crashes++;

  // 1. Directory: a random prefix of the pending ops reached the journal; inside
  //    it, ops on distinct names may have been reordered, i.e. some are missing.
  size_t keep = pending_.empty() ? 0 : std::uniform_int_distribution<size_t>(0, pending_.size())(rng);
  for (size_t i = 0; i < keep; i++) {
    const DirOp& op = pending_[i];
    if (U(rng) < model_.dir_op_drop_prob) { stats_.dir_ops_dropped++; continue; }
    switch (op.kind) {
      case DirOp::kCreate: durable_[op.a] = op.inode; break;
      case DirOp::kDelete: durable_.erase(op.a); break;
      case DirOp::kRename: {
        auto s = durable_.find(op.a);
        if (s != durable_.end()) { durable_[op.b] = s->second; durable_.erase(s); }
        else stats_.files_lost++;  // renamed an entry whose creation never became durable
        break;
      }
    }
  }
  stats_.dir_ops_dropped += pending_.size() - keep;
  for (auto& [name, ino] : live_) if (!durable_.count(name)) stats_.files_lost++;
  pending_.clear();
  live_ = durable_;

  // 2. File data: bytes past the synced length are at the mercy of write-back.
  std::set<Inode*> seen;
  for (auto& [name, ino] : live_) {
    if (!seen.insert(ino.get()).second) continue;
    uint64_t synced = std::min<uint64_t>(ino->synced_len, ino->data.size());
    uint64_t size = ino->data.size();
    if (size > synced) {
      if (U(rng) < model_.keep_all_prob) {
        ino->synced_len = size;
      } else {
        uint64_t cut = std::uniform_int_distribution<uint64_t>(synced, size)(rng);
        if (cut > synced && U(rng) < model_.page_loss_prob) {
          // a page in the kept tail was never written: zeros or stale garbage
          uint64_t first_page = (synced + model_.page_size - 1) / model_.page_size;
          uint64_t last_page = cut / model_.page_size;
          if (last_page > first_page) {
            uint64_t pg = std::uniform_int_distribution<uint64_t>(first_page, last_page - 1)(rng);
            uint64_t lo = pg * model_.page_size, hi = std::min(cut, lo + model_.page_size);
            bool garbage = U(rng) < 0.5;
            for (uint64_t i = lo; i < hi; i++) ino->data[i] = garbage ? static_cast<char>(rng()) : 0;
            stats_.pages_damaged++;
          }
        }
        stats_.bytes_truncated += size - cut;
        ino->data.resize(cut);
        ino->synced_len = cut;
      }
    }
  }
  crashed_ = false;
  crash_after_ = 0;
  ops_ = 0;
}

std::string MockFileSystem::DebugListing() {
  std::lock_guard<std::mutex> l(mu_);
  std::ostringstream os;
  for (auto& [name, ino] : live_)
    os << name << " size=" << ino->data.size() << " synced=" << ino->synced_len
       << (durable_.count(name) ? "" : " [entry unsynced]") << "\n";
  return os.str();
}

std::string MockFileSystem::ReadAll(const std::string& fname) {
  std::lock_guard<std::mutex> l(mu_);
  auto it = live_.find(fname);
  return it == live_.end() ? std::string() : it->second->data;
}

uint64_t MockFileSystem::SyncedSize(const std::string& fname) {
  std::lock_guard<std::mutex> l(mu_);
  auto it = live_.find(fname);
  return it == live_.end() ? 0 : it->second->synced_len;
}

}  // namespace lsm
