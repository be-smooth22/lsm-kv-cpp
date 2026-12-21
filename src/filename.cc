#include "filename.h"

#include <cstdio>

namespace lsm {

static std::string Numbered(const std::string& db, uint64_t n, const char* suffix) {
  char buf[64];
  std::snprintf(buf, sizeof(buf), "/%06llu%s", static_cast<unsigned long long>(n), suffix);
  return db + buf;
}
std::string LogFileName(const std::string& db, uint64_t n) { return Numbered(db, n, ".log"); }
std::string TableFileName(const std::string& db, uint64_t n) { return Numbered(db, n, ".sst"); }
std::string TempFileName(const std::string& db, uint64_t n) { return Numbered(db, n, ".tmp"); }
std::string ManifestFileName(const std::string& db, uint64_t n) {
  char buf[64];
  std::snprintf(buf, sizeof(buf), "/MANIFEST-%06llu", static_cast<unsigned long long>(n));
  return db + buf;
}
std::string CurrentFileName(const std::string& db) { return db + "/CURRENT"; }

bool ParseFileName(const std::string& name, uint64_t* number, FileType* type) {
  if (name == "CURRENT") { *number = 0; *type = FileType::kCurrent; return true; }
  if (name.rfind("MANIFEST-", 0) == 0) {
    char* end = nullptr;
    unsigned long long n = std::strtoull(name.c_str() + 9, &end, 10);
    if (end == name.c_str() + 9 || *end != '\0') return false;
    *number = n; *type = FileType::kManifest; return true;
  }
  char* end = nullptr;
  unsigned long long n = std::strtoull(name.c_str(), &end, 10);
  if (end == name.c_str()) return false;
  std::string suffix(end);
  *number = n;
  if (suffix == ".log") *type = FileType::kLog;
  else if (suffix == ".sst") *type = FileType::kTable;
  else if (suffix == ".tmp") *type = FileType::kTemp;
  else return false;
  return true;
}

}  // namespace lsm
