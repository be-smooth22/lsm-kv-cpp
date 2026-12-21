#pragma once
#include <string>
#include <string_view>

namespace lsm {

class Status {
 public:
  enum Code { kOk = 0, kNotFound, kCorruption, kIOError, kInvalidArgument, kNotSupported };

  Status() = default;
  static Status OK() { return Status(); }
  static Status NotFound(std::string_view m = "") { return Status(kNotFound, m); }
  static Status Corruption(std::string_view m = "") { return Status(kCorruption, m); }
  static Status IOError(std::string_view m = "") { return Status(kIOError, m); }
  static Status InvalidArgument(std::string_view m = "") { return Status(kInvalidArgument, m); }
  static Status NotSupported(std::string_view m = "") { return Status(kNotSupported, m); }

  bool ok() const { return code_ == kOk; }
  bool IsNotFound() const { return code_ == kNotFound; }
  bool IsCorruption() const { return code_ == kCorruption; }
  bool IsIOError() const { return code_ == kIOError; }
  Code code() const { return code_; }
  const std::string& message() const { return msg_; }

  std::string ToString() const {
    static const char* names[] = {"OK", "NotFound", "Corruption", "IOError", "InvalidArgument", "NotSupported"};
    std::string s = names[code_];
    if (!msg_.empty()) { s += ": "; s += msg_; }
    return s;
  }

 private:
  Status(Code c, std::string_view m) : code_(c), msg_(m) {}
  Code code_ = kOk;
  std::string msg_;
};

}  // namespace lsm
