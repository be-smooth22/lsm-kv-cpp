#pragma once
// Append-only record log used by the WAL and the MANIFEST.
// Record = fixed32 crc32c(len || payload) | fixed32 len | payload.
// The reader stops at the first truncated or checksum-failing record, so a torn
// tail only ever hides a suffix of the log, never a hole in the middle.
#include <memory>
#include <string>
#include <string_view>

#include "lsm/env.h"
#include "lsm/status.h"

namespace lsm {

class LogWriter {
 public:
  explicit LogWriter(std::unique_ptr<WritableFile> f) : file_(std::move(f)) {}
  Status AddRecord(std::string_view payload);
  Status Flush() { return file_->Flush(); }
  Status Sync() { return file_->Sync(); }
  Status Close() { return file_->Close(); }

 private:
  std::unique_ptr<WritableFile> file_;
};

class LogReader {
 public:
  explicit LogReader(std::string contents) : contents_(std::move(contents)) {}
  bool ReadRecord(std::string_view* record);
  // True if bytes remained after the last good record (torn write / garbage).
  bool truncated_tail() const { return truncated_; }
  size_t good_bytes() const { return pos_; }
  std::string last_error() const { return err_; }

 private:
  std::string contents_;
  size_t pos_ = 0;
  bool truncated_ = false;
  std::string err_;
};

}  // namespace lsm
