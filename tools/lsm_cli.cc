// lsm_cli <dbdir> put <k> <v> | get <k> | del <k> | scan [prefix] | stats | compact | fill <n>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "lsm/db.h"

using namespace lsm;

int main(int argc, char** argv) {
  if (argc < 3) { std::fprintf(stderr, "usage: lsm_cli <dbdir> put k v | get k | del k | scan [prefix] | stats | compact | fill n\n"); return 2; }
  Options o;
  std::unique_ptr<DB> db;
  Status s = DB::Open(o, argv[1], &db);
  if (!s.ok()) { std::fprintf(stderr, "open: %s\n", s.ToString().c_str()); return 1; }
  std::string cmd = argv[2];
  WriteOptions wo;
  wo.sync = true;
  if (cmd == "put" && argc == 5) {
    s = db->Put(wo, argv[3], argv[4]);
  } else if (cmd == "get" && argc == 4) {
    std::string v;
    s = db->Get(ReadOptions(), argv[3], &v);
    if (s.ok()) std::printf("%s\n", v.c_str());
  } else if (cmd == "del" && argc == 4) {
    s = db->Delete(wo, argv[3]);
  } else if (cmd == "scan") {
    std::string prefix = argc > 3 ? argv[3] : "";
    auto it = db->NewIterator(ReadOptions());
    for (it->Seek(prefix); it->Valid() && it->key().substr(0, prefix.size()) == prefix; it->Next())
      std::printf("%.*s\t%.*s\n", static_cast<int>(it->key().size()), it->key().data(), static_cast<int>(it->value().size()), it->value().data());
    s = it->status();
  } else if (cmd == "stats") {
    DBStats st = db->GetStats();
    std::printf("%s\nflushes=%llu compactions=%llu trivial_moves=%llu seq=%llu\n", st.level_summary.c_str(),
                static_cast<unsigned long long>(st.flushes), static_cast<unsigned long long>(st.compactions),
                static_cast<unsigned long long>(st.trivial_moves), static_cast<unsigned long long>(db->LatestSequence()));
  } else if (cmd == "compact") {
    s = db->CompactAll();
  } else if (cmd == "fill" && argc == 4) {
    long n = std::atol(argv[3]);
    for (long i = 0; i < n && s.ok(); i++) s = db->Put(WriteOptions(), "key" + std::to_string(i), "value" + std::to_string(i));
    if (s.ok()) s = db->WaitForCompaction();
  } else {
    std::fprintf(stderr, "bad command\n");
    return 2;
  }
  if (!s.ok()) { std::fprintf(stderr, "%s\n", s.ToString().c_str()); return 1; }
  return 0;
}
