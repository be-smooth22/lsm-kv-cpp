// Power-cut fuzzer driver. Example:
//   fuzz_powercut --iterations=1000 --seed=1
//   fuzz_powercut --iterations=200 --bug=dir      (reproduce FUZZ_FINDINGS.md)
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "fuzz/powercut_fuzzer.h"

int main(int argc, char** argv) {
  lsm::FuzzConfig cfg;
  for (int i = 1; i < argc; i++) {
    std::string a = argv[i];
    auto val = [&](const char* name) -> const char* {
      size_t n = std::strlen(name);
      return a.compare(0, n, name) == 0 ? a.c_str() + n : nullptr;
    };
    if (const char* v = val("--iterations=")) cfg.iterations = std::atoi(v);
    else if (const char* v = val("--seed=")) cfg.seed = std::strtoull(v, nullptr, 10);
    else if (const char* v = val("--first=")) cfg.first_iteration = std::atoi(v);
    else if (const char* v = val("--ops=")) cfg.ops_per_round = std::atoi(v);
    else if (const char* v = val("--rounds=")) cfg.max_rounds = std::atoi(v);
    else if (const char* v = val("--keys=")) cfg.key_space = std::atoi(v);
    else if (const char* v = val("--sync_prob=")) cfg.sync_prob = std::atof(v);
    else if (const char* v = val("--bug=")) cfg.bug = v;
    else if (a == "--verbose") cfg.verbose = true;
    else { std::fprintf(stderr, "unknown flag %s\n", argv[i]); return 2; }
  }
  if (!cfg.bug.empty() && cfg.bug != "wal" && cfg.bug != "dir" && cfg.bug != "current") {
    std::fprintf(stderr, "--bug must be wal|dir|current\n");
    return 2;
  }
  std::printf("power-cut fuzzer: iterations=%d seed=%llu ops/round=%d rounds=%d keys=%d sync_prob=%.2f bug=%s\n",
              cfg.iterations, static_cast<unsigned long long>(cfg.seed), cfg.ops_per_round, cfg.max_rounds,
              cfg.key_space, cfg.sync_prob, cfg.bug.empty() ? "none" : cfg.bug.c_str());
  lsm::FuzzReport rep = lsm::RunPowerCutFuzz(cfg);
  std::printf("%s", rep.Summary().c_str());
  if (rep.failures > 0 && !rep.first_failures.empty() && cfg.verbose) {
    std::printf("--- listing after the first failing crash ---\n%s", rep.first_failures[0].listing.c_str());
  }
  return rep.failures == 0 ? 0 : 1;
}
