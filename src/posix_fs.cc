#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>

#include "lsm/env.h"

namespace lsm {

Status FileSystem::ReadFileToString(const std::string& fname, std::string* out) {
  std::unique_ptr<RandomAccessFile> f;
  Status s = NewRandomAccessFile(fname, &f);
  if (!s.ok()) return s;
  return f->Read(0, f->Size(), out);
}

namespace {

Status ErrnoStatus(const std::string& ctx, int err) {
  return Status::IOError(ctx + ": " + std::strerror(err));
}

class PosixWritableFile : public WritableFile {
 public:
  PosixWritableFile(std::string name, int fd, bool fullfsync) : name_(std::move(name)), fd_(fd), fullfsync_(fullfsync) {
    buf_.reserve(kBuf);
  }
  ~PosixWritableFile() override {
    if (fd_ >= 0) { FlushBuffer(); ::close(fd_); }
  }
  Status Append(std::string_view data) override {
    if (buf_.size() + data.size() <= kBuf) { buf_.append(data); return Status::OK(); }
    Status s = FlushBuffer();
    if (!s.ok()) return s;
    if (data.size() >= kBuf) return WriteAll(data);
    buf_.append(data);
    return Status::OK();
  }
  Status Flush() override { return FlushBuffer(); }
  Status Sync() override {
    Status s = FlushBuffer();
    if (!s.ok()) return s;
#if defined(__APPLE__)
    if (fullfsync_) {
      if (::fcntl(fd_, F_FULLFSYNC) < 0) return ErrnoStatus("F_FULLFSYNC " + name_, errno);
      return Status::OK();
    }
#endif
    if (::fsync(fd_) < 0) return ErrnoStatus("fsync " + name_, errno);
    return Status::OK();
  }
  Status Close() override {
    Status s = FlushBuffer();
    if (fd_ >= 0 && ::close(fd_) < 0 && s.ok()) s = ErrnoStatus("close " + name_, errno);
    fd_ = -1;
    return s;
  }

 private:
  static constexpr size_t kBuf = 64 * 1024;
  Status FlushBuffer() {
    if (buf_.empty()) return Status::OK();
    Status s = WriteAll(buf_);
    buf_.clear();
    return s;
  }
  Status WriteAll(std::string_view d) {
    while (!d.empty()) {
      ssize_t r = ::write(fd_, d.data(), d.size());
      if (r < 0) { if (errno == EINTR) continue; return ErrnoStatus("write " + name_, errno); }
      d.remove_prefix(r);
    }
    return Status::OK();
  }
  std::string name_;
  int fd_;
  bool fullfsync_;
  std::string buf_;
};

class PosixRandomAccessFile : public RandomAccessFile {
 public:
  PosixRandomAccessFile(std::string name, int fd, uint64_t size) : name_(std::move(name)), fd_(fd), size_(size) {}
  ~PosixRandomAccessFile() override { ::close(fd_); }
  Status Read(uint64_t offset, size_t n, std::string* out) const override {
    out->resize(n);
    size_t got = 0;
    while (got < n) {
      ssize_t r = ::pread(fd_, out->data() + got, n - got, offset + got);
      if (r < 0) { if (errno == EINTR) continue; return ErrnoStatus("pread " + name_, errno); }
      if (r == 0) break;
      got += r;
    }
    out->resize(got);
    return Status::OK();
  }
  uint64_t Size() const override { return size_; }

 private:
  std::string name_;
  int fd_;
  uint64_t size_;
};

class PosixFileSystem : public FileSystem {
 public:
  explicit PosixFileSystem(bool fullfsync) : fullfsync_(fullfsync) {}
  Status NewWritableFile(const std::string& fname, std::unique_ptr<WritableFile>* result) override {
    int fd = ::open(fname.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) return ErrnoStatus("open " + fname, errno);
    *result = std::make_unique<PosixWritableFile>(fname, fd, fullfsync_);
    return Status::OK();
  }
  Status NewRandomAccessFile(const std::string& fname, std::unique_ptr<RandomAccessFile>* result) override {
    int fd = ::open(fname.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return ErrnoStatus("open " + fname, errno);
    struct stat st;
    if (::fstat(fd, &st) < 0) { int e = errno; ::close(fd); return ErrnoStatus("fstat " + fname, e); }
    *result = std::make_unique<PosixRandomAccessFile>(fname, fd, st.st_size);
    return Status::OK();
  }
  Status CreateDir(const std::string& dir) override {
    if (::mkdir(dir.c_str(), 0755) < 0 && errno != EEXIST) return ErrnoStatus("mkdir " + dir, errno);
    return Status::OK();
  }
  Status GetChildren(const std::string& dir, std::vector<std::string>* names) override {
    names->clear();
    DIR* d = ::opendir(dir.c_str());
    if (!d) return ErrnoStatus("opendir " + dir, errno);
    while (dirent* e = ::readdir(d)) {
      std::string n = e->d_name;
      if (n != "." && n != "..") names->push_back(n);
    }
    ::closedir(d);
    return Status::OK();
  }
  Status DeleteFile(const std::string& fname) override {
    if (::unlink(fname.c_str()) < 0) return ErrnoStatus("unlink " + fname, errno);
    return Status::OK();
  }
  Status RenameFile(const std::string& src, const std::string& dst) override {
    if (::rename(src.c_str(), dst.c_str()) < 0) return ErrnoStatus("rename " + src, errno);
    return Status::OK();
  }
  Status SyncDir(const std::string& dir) override {
    int fd = ::open(dir.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return ErrnoStatus("open dir " + dir, errno);
    Status s;
#if defined(__APPLE__)
    if (fullfsync_) {
      if (::fcntl(fd, F_FULLFSYNC) < 0) s = ErrnoStatus("F_FULLFSYNC dir " + dir, errno);
    } else
#endif
    if (::fsync(fd) < 0) s = ErrnoStatus("fsync dir " + dir, errno);
    ::close(fd);
    return s;
  }
  bool FileExists(const std::string& fname) override { return ::access(fname.c_str(), F_OK) == 0; }
  Status GetFileSize(const std::string& fname, uint64_t* size) override {
    struct stat st;
    if (::stat(fname.c_str(), &st) < 0) return ErrnoStatus("stat " + fname, errno);
    *size = st.st_size;
    return Status::OK();
  }

 private:
  bool fullfsync_;
};

}  // namespace

std::unique_ptr<FileSystem> NewPosixFileSystem(bool use_fullfsync) {
  return std::make_unique<PosixFileSystem>(use_fullfsync);
}

FileSystem* DefaultFileSystem() {
  static PosixFileSystem fs(true);
  return &fs;
}

}  // namespace lsm
