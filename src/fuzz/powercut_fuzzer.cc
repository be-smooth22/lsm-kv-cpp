#include "fuzz/powercut_fuzzer.h"

#include <cstdio>
#include <map>
#include <random>
#include <sstream>

#include "lsm/db.h"

namespace lsm {

namespace {

struct Op {
  bool is_put;
  std::string key, value;
  uint64_t seq;   // sequence number of the last entry of the write
  bool acked;     // the write returned OK
};

struct State {
  std::vector<Op> history;
  size_t durable_upto = 0;  // history[0..durable_upto) was acknowledged as durable
  std::map<std::string, std::string> model;  // state after the whole history
};

std::map<std::string, std::string> ModelAt(const std::vector<Op>& h, size_t k) {
  std::map<std::string, std::string> m;
  for (size_t i = 0; i < k; i++) {
    if (h[i].is_put) m[h[i].key] = h[i].value; else m.erase(h[i].key);
  }
  return m;
}

std::string Key(std::mt19937_64& rng, int key_space) {
  char b[32];
  std::snprintf(b, sizeof(b), "key%04d", static_cast<int>(rng() % key_space));
  return b;
}

std::string Value(std::mt19937_64& rng, uint64_t counter) {
  std::string v = "v" + std::to_string(counter) + "_";
  size_t pad = rng() % 64;
  for (size_t i = 0; i < pad; i++) v.push_back('a' + rng() % 26);
  return v;
}

// Compare the DB (as of snapshot, or latest) against `expected`. Returns "" on success.
std::string CheckState(DB* db, const std::map<std::string, std::string>& expected, const Snapshot* snap,
                       std::mt19937_64& rng, int key_space) {
  ReadOptions ro;
  ro.snapshot = snap;
  auto it = db->NewIterator(ro);
  auto e = expected.begin();
  for (it->SeekToFirst(); it->Valid(); it->Next(), ++e) {
    if (e == expected.end()) return "iterator yields extra key " + std::string(it->key()) + " (model has " + std::to_string(expected.size()) + " keys)";
    if (it->key() != e->first) return "iterator key mismatch: db=" + std::string(it->key()) + " model=" + e->first;
    if (it->value() != e->second) return "iterator value mismatch at " + e->first + ": db=" + std::string(it->value()) + " model=" + e->second;
  }
  if (!it->status().ok()) return "iterator error: " + it->status().ToString();
  if (e != expected.end()) return "iterator missing key " + e->first;
  for (auto& [k, v] : expected) {
    std::string got;
    Status s = db->Get(ro, k, &got);
    if (!s.ok()) return "Get(" + k + ") = " + s.ToString() + ", expected value";
    if (got != v) return "Get(" + k + ") value mismatch";
  }
  for (int i = 0; i < 3; i++) {
    std::string k = Key(rng, key_space);
    if (expected.count(k)) continue;
    std::string got;
    Status s = db->Get(ro, k, &got);
    if (!s.IsNotFound()) return "Get(" + k + ") = " + s.ToString() + ", expected NotFound";
  }
  return "";
}

Options FuzzOptions(MockFileSystem* fs, const FuzzConfig& cfg) {
  Options o;
  o.fs = fs;
  o.write_buffer_size = 1024;      // tiny: flushes every few writes
  o.l0_compaction_trigger = 2;
  o.l0_slowdown_trigger = 4;
  o.l0_stop_trigger = 6;
  o.target_file_size = 1024;
  o.max_bytes_for_level_base = 4096;
  o.level_multiplier = 4;
  o.num_levels = 4;
  o.block_size = 128;
  o.block_cache_bytes = 4096;
  o.bloom_bits_per_key = 10;
  o.sync_compaction = true;        // deterministic: everything happens in the caller's thread
  o.bug_no_wal_sync = cfg.bug == "wal";
  o.bug_no_dir_sync = cfg.bug == "dir";
  o.bug_unsafe_current = cfg.bug == "current";
  return o;
}

}  // namespace

std::string FuzzReport::Summary() const {
  std::ostringstream os;
  os << "iterations=" << iterations << " crashes=" << crashes << " (during open: " << crashes_during_open << ")"
     << " ops=" << ops << " sync_acked_writes=" << sync_acked_writes << " snapshot_checks=" << snapshot_checks
     << " torn_logs_recovered=" << torn_logs_recovered << "\n"
     << "mock fs: appends=" << fs.appends << " file_syncs=" << fs.file_syncs << " dir_syncs=" << fs.dir_syncs
     << " creates=" << fs.creates << " renames=" << fs.renames << " deletes=" << fs.deletes << "\n"
     << "damage applied: files_lost=" << fs.files_lost << " bytes_truncated=" << fs.bytes_truncated
     << " pages_damaged=" << fs.pages_damaged << " dir_ops_dropped=" << fs.dir_ops_dropped << "\n"
     << "failures=" << failures << "\n";
  for (auto& f : first_failures)
    os << "  FAIL iteration=" << f.iteration << " round=" << f.round << " seed=" << f.seed << ": " << f.reason << "\n";
  return os.str();
}

FuzzReport RunPowerCutFuzz(const FuzzConfig& cfg) {
  FuzzReport rep;
  const std::string dbname = "fuzzdb";
  for (int iter = cfg.first_iteration; iter < cfg.first_iteration + cfg.iterations; iter++) {
    uint64_t seed = cfg.seed * 1000003ull + static_cast<uint64_t>(iter);
    std::mt19937_64 rng(seed);
    uint64_t value_counter = 0;  // per iteration so --first=N replays exactly
    std::uniform_real_distribution<double> U(0.0, 1.0);
    MockFileSystem fs;
    Options opts = FuzzOptions(&fs, cfg);
    State st;
    std::unique_ptr<DB> db;
    std::string failure;
    int round = 0;

    auto fail = [&](const std::string& why) {
      if (failure.empty()) failure = why;
    };

    // open (optionally crashing during recovery), retry after the crash
    auto open = [&](bool allow_crash) -> bool {
      for (int attempt = 0; attempt < 5; attempt++) {
        if (allow_crash && attempt == 0 && U(rng) < 0.3) fs.SetCrashAfterOps(1 + rng() % 25);
        else fs.SetCrashAfterOps(0);
        Status s = DB::Open(opts, dbname, &db);
        if (s.ok() && !fs.crashed()) { fs.SetCrashAfterOps(0); return true; }
        if (fs.crashed()) {  // during recovery or the compaction Open kicks off
          db.reset();
          rep.crashes++;
          rep.crashes_during_open++;
          fs.ApplyCrash(rng);
          continue;
        }
        fail("open failed: " + s.ToString());
        return false;
      }
      fail("open kept crashing");
      return false;
    };

    auto record = [&](bool is_put, const std::string& k, const std::string& v, uint64_t seq, bool ok) {
      st.history.push_back(Op{is_put, k, v, seq, ok});
      if (is_put) st.model[k] = v; else st.model.erase(k);
    };

    // One write op against the DB; returns false once the fs has crashed.
    auto do_write = [&](bool is_put, bool sync, const std::string& k, const std::string& v) -> bool {
      uint64_t before = db->LatestSequence();
      WriteOptions wo;
      wo.sync = sync;
      Status s = is_put ? db->Put(wo, k, v) : db->Delete(wo, k);
      rep.ops++;
      if (s.ok()) {
        record(is_put, k, v, db->LatestSequence(), true);
        if (sync) { st.durable_upto = st.history.size(); rep.sync_acked_writes++; }
        return true;
      }
      if (fs.crashed()) {
        // unacknowledged: may or may not survive; it would carry seq before+1
        record(is_put, k, v, before + 1, false);
        return false;
      }
      fail("write failed without a crash: " + s.ToString());
      return false;
    };

    if (!open(true)) goto done;

    for (round = 0; round < cfg.max_rounds && failure.empty(); round++) {
      fs.SetCrashAfterOps(1 + rng() % 400);
      for (int op = 0; op < cfg.ops_per_round && !fs.crashed() && failure.empty(); op++) {
        int r = rng() % 100;
        bool sync = U(rng) < cfg.sync_prob;
        if (r < 55) {
          do_write(true, sync, Key(rng, cfg.key_space), Value(rng, ++value_counter));
        } else if (r < 75) {
          do_write(false, sync, Key(rng, cfg.key_space), "");
        } else if (r < 88) {
          WriteBatch b;
          std::vector<Op> ops;
          int n = 2 + rng() % 4;
          for (int i = 0; i < n; i++) {
            bool put = rng() % 3 != 0;
            std::string k = Key(rng, cfg.key_space), v = put ? Value(rng, ++value_counter) : "";
            if (put) b.Put(k, v); else b.Delete(k);
            ops.push_back(Op{put, k, v, 0, false});
          }
          uint64_t before = db->LatestSequence();
          WriteOptions wo;
          wo.sync = sync;
          Status s = db->Write(wo, &b);
          rep.ops++;
          if (s.ok() || fs.crashed()) {
            uint64_t seq = s.ok() ? db->LatestSequence() : before + n;
            for (auto& o : ops) record(o.is_put, o.key, o.value, seq, s.ok());  // one batch = one seq, atomic
            if (s.ok() && sync) { st.durable_upto = st.history.size(); rep.sync_acked_writes++; }
          } else {
            fail("batch write failed without a crash: " + s.ToString());
          }
        } else if (r < 94) {
          // MVCC: a snapshot must keep seeing the state it was taken at
          const Snapshot* snap = db->GetSnapshot();
          auto frozen = st.model;
          for (int i = 0; i < 4 && !fs.crashed(); i++) {
            bool put = rng() % 2;
            do_write(put, U(rng) < cfg.sync_prob, Key(rng, cfg.key_space), put ? Value(rng, ++value_counter) : "");
          }
          if (!fs.crashed()) {
            std::string err = CheckState(db.get(), frozen, snap, rng, cfg.key_space);
            rep.snapshot_checks++;
            if (!err.empty()) {
              std::string got;
              Status s2 = db->Get(ReadOptions(), frozen.begin()->first, &got);
              fail("snapshot check (snapshot seq=" + std::to_string(snap->sequence()) + ", latest=" +
                   std::to_string(db->LatestSequence()) + ", " + db->GetStats().level_summary + "): " + err);
            }
          }
          db->ReleaseSnapshot(snap);
        } else if (r < 97) {
          Status s = db->Flush();
          rep.ops++;
          if (s.ok()) st.durable_upto = st.history.size();
          else if (!fs.crashed()) fail("flush failed without a crash: " + s.ToString());
        } else {
          std::string err = CheckState(db.get(), st.model, nullptr, rng, cfg.key_space);
          if (!err.empty() && !fs.crashed()) fail("live state check: " + err);
        }
      }
      if (!failure.empty()) break;
      if (!fs.crashed()) fs.CrashNow();  // pull the plug wherever we are
      rep.crashes++;
      db.reset();
      fs.ApplyCrash(rng);

      if (!open(true)) break;
      rep.torn_logs_recovered += db->GetStats().recovered_torn_logs;
      uint64_t recovered = db->LatestSequence();
      // I2: acknowledged-durable writes survived
      if (st.durable_upto > 0 && recovered < st.history[st.durable_upto - 1].seq) {
        fail("acked write lost: last sync-acked seq=" + std::to_string(st.history[st.durable_upto - 1].seq) +
             " but recovered seq=" + std::to_string(recovered) + " (" +
             std::to_string(st.durable_upto - 1) + " ops durable, history=" + std::to_string(st.history.size()) + ")");
        break;
      }
      // I3: recovered state == history prefix ending at the recovered seq
      size_t k = 0;
      while (k < st.history.size() && st.history[k].seq <= recovered) k++;
      if (k > 0 && st.history[k - 1].seq != recovered && !(k == st.history.size())) {
        // recovered seq must be exactly one of the write boundaries
        fail("recovered seq " + std::to_string(recovered) + " is not a write boundary");
        break;
      }
      auto expected = ModelAt(st.history, k);
      std::string err = CheckState(db.get(), expected, nullptr, rng, cfg.key_space);
      if (!err.empty()) {
        fail("recovered state is not the history prefix (k=" + std::to_string(k) + "/" + std::to_string(st.history.size()) +
             ", durable_upto=" + std::to_string(st.durable_upto) + "): " + err);
        break;
      }
      st.history.resize(k);
      st.durable_upto = k;  // recovery flushed the WAL into a synced SST
      st.model = expected;
    }

    if (failure.empty() && db) {
      // clean close + reopen must reproduce the full model
      db.reset();
      fs.SetCrashAfterOps(0);
      Status s = DB::Open(opts, dbname, &db);
      if (!s.ok()) fail("clean reopen failed: " + s.ToString());
      else {
        std::string err = CheckState(db.get(), st.model, nullptr, rng, cfg.key_space);
        if (!err.empty()) fail("clean reopen: " + err);
      }
    }

  done:
    db.reset();
    auto fst = fs.stats();
    rep.fs.appends += fst.appends; rep.fs.file_syncs += fst.file_syncs; rep.fs.dir_syncs += fst.dir_syncs;
    rep.fs.creates += fst.creates; rep.fs.deletes += fst.deletes; rep.fs.renames += fst.renames;
    rep.fs.crashes += fst.crashes; rep.fs.files_lost += fst.files_lost; rep.fs.bytes_truncated += fst.bytes_truncated;
    rep.fs.pages_damaged += fst.pages_damaged; rep.fs.dir_ops_dropped += fst.dir_ops_dropped;
    rep.iterations++;
    if (!failure.empty()) {
      rep.failures++;
      if (static_cast<int>(rep.first_failures.size()) < cfg.max_failures_kept)
        rep.first_failures.push_back(FuzzFailure{iter, round, seed, failure, fs.DebugListing()});
      if (cfg.verbose) std::fprintf(stderr, "iteration %d (seed %llu) FAILED: %s\n", iter, static_cast<unsigned long long>(seed), failure.c_str());
    }
  }
  return rep;
}

}  // namespace lsm
