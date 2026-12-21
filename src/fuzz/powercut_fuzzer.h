#pragma once
// Power-cut fuzzer: random Put/Delete/batch/snapshot/flush sequences on a DB
// backed by MockFileSystem, a crash at a random filesystem op, recovery, and
// invariant checks:
//   I1  the DB reopens (no torn SST / manifest / CURRENT is fatal);
//   I2  every write acknowledged with sync=true (or before a Flush) is present;
//   I3  the recovered state equals history[0..k) for some k: a prefix of the
//       acknowledged history, no holes, no partial batch;
//   I4  snapshots see exactly the state they were taken at (MVCC), and
//       Get/iterate agree with the model throughout.
#include <cstdint>
#include <string>
#include <vector>

#include "lsm/mock_fs.h"

namespace lsm {

struct FuzzConfig {
  uint64_t seed = 1;
  int iterations = 1000;
  int first_iteration = 0;   // to replay one failing iteration
  int ops_per_round = 150;   // ops between crashes
  int max_rounds = 3;        // crashes per iteration
  int key_space = 40;
  double sync_prob = 0.2;    // share of writes with WriteOptions::sync
  std::string bug;           // "", "wal", "dir", "current"
  bool verbose = false;
  int max_failures_kept = 5;
};

struct FuzzFailure {
  int iteration = 0;
  int round = 0;
  uint64_t seed = 0;
  std::string reason;
  std::string listing;
};

struct FuzzReport {
  int iterations = 0;
  int crashes = 0;
  int crashes_during_open = 0;
  int failures = 0;
  uint64_t ops = 0;
  uint64_t sync_acked_writes = 0;
  uint64_t snapshot_checks = 0;
  uint64_t torn_logs_recovered = 0;
  MockFileSystem::Stats fs;  // summed over iterations
  std::vector<FuzzFailure> first_failures;
  std::string Summary() const;
};

FuzzReport RunPowerCutFuzz(const FuzzConfig& cfg);

}  // namespace lsm
