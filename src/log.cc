#include "log.h"

#include "lsm/coding.h"
#include "lsm/crc32c.h"

namespace lsm {

Status LogWriter::AddRecord(std::string_view payload) {
  std::string rec;
  rec.reserve(payload.size() + 8);
  PutFixed32(&rec, 0);
  PutFixed32(&rec, static_cast<uint32_t>(payload.size()));
  rec.append(payload.data(), payload.size());
  uint32_t crc = Crc32c(rec.data() + 4, rec.size() - 4);
  char b[4]; std::memcpy(b, &crc, 4);
  rec.replace(0, 4, b, 4);
  return file_->Append(rec);
}

bool LogReader::ReadRecord(std::string_view* record) {
  if (pos_ == contents_.size()) return false;
  if (contents_.size() - pos_ < 8) { truncated_ = true; err_ = "truncated header"; return false; }
  uint32_t crc = DecodeFixed32(contents_.data() + pos_);
  uint32_t len = DecodeFixed32(contents_.data() + pos_ + 4);
  if (len > contents_.size() - pos_ - 8) { truncated_ = true; err_ = "truncated payload"; return false; }
  if (Crc32c(contents_.data() + pos_ + 4, len + 4) != crc) { truncated_ = true; err_ = "checksum mismatch"; return false; }
  *record = std::string_view(contents_.data() + pos_ + 8, len);
  pos_ += 8 + len;
  return true;
}

}  // namespace lsm
