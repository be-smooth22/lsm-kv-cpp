#pragma once
#include <cstdint>
#include <string>

namespace lsm {

enum class FileType { kLog, kTable, kManifest, kCurrent, kTemp, kUnknown };

std::string LogFileName(const std::string& db, uint64_t n);
std::string TableFileName(const std::string& db, uint64_t n);
std::string ManifestFileName(const std::string& db, uint64_t n);
std::string CurrentFileName(const std::string& db);
std::string TempFileName(const std::string& db, uint64_t n);
bool ParseFileName(const std::string& name, uint64_t* number, FileType* type);

}  // namespace lsm
