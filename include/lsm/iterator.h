#pragma once
#include <string_view>

#include "lsm/status.h"

namespace lsm {

// Forward-only iterator. Internal iterators yield internal keys (user_key +
// 8-byte seq/type trailer); the DB iterator yields user keys.
class Iterator {
 public:
  virtual ~Iterator() = default;
  virtual bool Valid() const = 0;
  virtual void SeekToFirst() = 0;
  virtual void Seek(std::string_view target) = 0;
  virtual void Next() = 0;
  virtual std::string_view key() const = 0;
  virtual std::string_view value() const = 0;
  virtual Status status() const = 0;
};

}  // namespace lsm
