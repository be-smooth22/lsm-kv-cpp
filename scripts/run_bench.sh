#!/bin/bash
# Reproduces RESULTS.md: 3 runs x {1,4} threads of fillseq/readrandom/fillrandom/readrandom/readseq
# at 1M ops (16 B keys, 100 B values), one sync=1 run and one rate-limited run. Output in results/.
set -e
cd "$(dirname "$0")/.."
BIN=build/db_bench
OUT=results
mkdir -p $OUT
DBDIR=${DBDIR:-/tmp/lsm-bench-db}
NUM=${NUM:-1000000}
echo "machine: $(sysctl -n machdep.cpu.brand_string), $(sysctl -n hw.ncpu) cores, $(( $(sysctl -n hw.memsize) / 1073741824 )) GB, $(sw_vers -productName) $(sw_vers -productVersion)" | tee $OUT/bench-machine.txt
echo "ssd: $(system_profiler SPNVMeDataType 2>/dev/null | grep -E 'Model:' | head -1 | sed 's/^ *//')" | tee -a $OUT/bench-machine.txt
echo "compiler: $(clang++ --version | head -1)" | tee -a $OUT/bench-machine.txt
echo "date: $(date)" | tee -a $OUT/bench-machine.txt
for T in 1 4; do
  for RUN in 1 2 3; do
    rm -rf $DBDIR
    echo "=== threads=$T run=$RUN num=$NUM"
    $BIN --db=$DBDIR --num=$NUM --threads=$T --write_buffer_size=16777216 \
      --benchmarks=fillseq,waitforcompaction,readrandom,fillrandom,waitforcompaction,readrandom,readseq \
      | tee $OUT/bench-t${T}-run${RUN}.txt
  done
done
rm -rf $DBDIR
echo "=== sync writes (F_FULLFSYNC per group commit), 1 and 4 threads, 3000 ops"
$BIN --db=$DBDIR --num=3000 --threads=1 --sync=1 --benchmarks=fillrandom | tee $OUT/bench-sync-t1.txt
rm -rf $DBDIR
$BIN --db=$DBDIR --num=3000 --threads=4 --sync=1 --benchmarks=fillrandom | tee $OUT/bench-sync-t4.txt
rm -rf $DBDIR
echo "=== compaction rate limiter at 32 MB/s"
$BIN --db=$DBDIR --num=$NUM --threads=1 --write_buffer_size=16777216 --rate_limit=33554432 \
  --benchmarks=fillrandom,waitforcompaction,readrandom | tee $OUT/bench-ratelimit-32MBps.txt
rm -rf $DBDIR
python3 -I scripts/summarize_bench.py $OUT > $OUT/bench-summary.md
cat $OUT/bench-summary.md
