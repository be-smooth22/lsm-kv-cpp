#pragma once
// Everything the engine does to storage goes through FileSystem, so a mock
// can model what a power cut does to unsynced data, metadata and directory entries.
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "lsm/status.h"

namespace lsm {

class WritableFile {
 public:
  virtual ~WritableFile() = default;
  virtual Status Append(std::string_view data) = 0;
  virtual Status Flush() = 0;  // hand buffered bytes to the OS (not durable)
  virtual Status Sync() = 0;   // make the file's data + size durable (fsync); NOT its directory entry
  virtual Status Close() = 0;
};

class RandomAccessFile {
 public:
  virtual ~RandomAccessFile() = default;
  virtual Status Read(uint64_t offset, size_t n, std::string* out) const = 0;
  virtual uint64_t Size() const = 0;
};

class FileSystem {
 public:
  virtual ~FileSystem() = default;
  virtual Status NewWritableFile(const std::string& fname, std::unique_ptr<WritableFile>* result) = 0;  // create or truncate
  virtual Status NewRandomAccessFile(const std::string& fname, std::unique_ptr<RandomAccessFile>* result) = 0;
  virtual Status CreateDir(const std::string& dir) = 0;  // ok if it exists
  virtual Status GetChildren(const std::string& dir, std::vector<std::string>* names) = 0;
  virtual Status DeleteFile(const std::string& fname) = 0;
  virtual Status RenameFile(const std::string& src, const std::string& dst) = 0;
  virtual Status SyncDir(const std::string& dir) = 0;  // make directory entries (create/rename/delete) durable
  virtual bool FileExists(const std::string& fname) = 0;
  virtual Status GetFileSize(const std::string& fname, uint64_t* size) = 0;

  Status ReadFileToString(const std::string& fname, std::string* out);
};

// The real filesystem. use_fullfsync: on macOS fsync(2) does not flush the drive
// cache; F_FULLFSYNC does. Defaults to the durable choice.
std::unique_ptr<FileSystem> NewPosixFileSystem(bool use_fullfsync = true);
FileSystem* DefaultFileSystem();

}  // namespace lsm
