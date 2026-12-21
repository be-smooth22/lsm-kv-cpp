#include <gtest/gtest.h>

#include <random>

#include "bloom.h"
#include "log.h"
#include "lsm/coding.h"
#include "lsm/crc32c.h"
#include "lsm/internal_key.h"
#include "lsm/mock_fs.h"
#include "lsm/write_batch.h"
#include "memtable.h"
#include "rate_limiter.h"

using namespace lsm;

TEST(Crc32c, KnownVector) {
  EXPECT_EQ(Crc32c("123456789"), 0xE3069283u);
  EXPECT_EQ(Crc32c(""), 0u);
  std::string big(10000, 'x');
  EXPECT_NE(Crc32c(big), Crc32c(big.substr(1)));
}

TEST(Coding, VarintRoundTrip) {
  std::string s;
  for (uint64_t v : {0ull, 1ull, 127ull, 128ull, 300ull, 1ull << 32, ~0ull}) PutVarint64(&s, v);
  std::string_view in(s);
  for (uint64_t v : {0ull, 1ull, 127ull, 128ull, 300ull, 1ull << 32, ~0ull}) {
    uint64_t got;
    ASSERT_TRUE(GetVarint64(&in, &got));
    EXPECT_EQ(got, v);
  }
  EXPECT_TRUE(in.empty());
}

TEST(InternalKey, OrderIsUserKeyAscThenSeqDesc) {
  std::string a = MakeInternalKey("a", 5, kTypeValue), a9 = MakeInternalKey("a", 9, kTypeDeletion), b = MakeInternalKey("b", 1, kTypeValue);
  EXPECT_LT(CompareInternalKey(a9, a), 0);  // newer first
  EXPECT_LT(CompareInternalKey(a, b), 0);
  LookupKey lk("a", 7);
  EXPECT_LT(CompareInternalKey(a9, lk.internal_key()), 0);
  EXPECT_GT(CompareInternalKey(a, lk.internal_key()), 0);
  ParsedInternalKey p;
  ASSERT_TRUE(ParseInternalKey(a9, &p));
  EXPECT_EQ(p.user_key, "a"); EXPECT_EQ(p.sequence, 9u); EXPECT_EQ(p.type, kTypeDeletion);
}

TEST(MemTable, NewestVisibleVersionWins) {
  MemTable m;
  m.Add(1, kTypeValue, "k", "v1");
  m.Add(2, kTypeValue, "k", "v2");
  m.Add(3, kTypeDeletion, "k", "");
  std::string v; Status s;
  ASSERT_TRUE(m.Get(LookupKey("k", 1), &v, &s)); EXPECT_TRUE(s.ok()); EXPECT_EQ(v, "v1");
  ASSERT_TRUE(m.Get(LookupKey("k", 2), &v, &s)); EXPECT_EQ(v, "v2");
  ASSERT_TRUE(m.Get(LookupKey("k", 3), &v, &s)); EXPECT_TRUE(s.IsNotFound());
  EXPECT_FALSE(m.Get(LookupKey("zzz", 3), &v, &s));
  auto it = m.NewIterator();
  it->SeekToFirst();
  ASSERT_TRUE(it->Valid());
  EXPECT_EQ(ExtractSequence(it->key()), 3u);
  it->Next(); EXPECT_EQ(ExtractSequence(it->key()), 2u);
  it->Next(); EXPECT_EQ(ExtractSequence(it->key()), 1u);
  it->Next(); EXPECT_FALSE(it->Valid());
  EXPECT_EQ(m.NumEntries(), 3u);
  EXPECT_GT(m.ApproximateMemoryUsage(), 0u);
}

TEST(MemTable, ManyKeysSorted) {
  MemTable m;
  std::mt19937 rng(1);
  std::vector<int> ks(2000);
  for (int i = 0; i < 2000; i++) ks[i] = i;
  std::shuffle(ks.begin(), ks.end(), rng);
  for (int k : ks) m.Add(k + 1, kTypeValue, "k" + std::to_string(100000 + k), "v");
  auto it = m.NewIterator();
  std::string prev;
  int n = 0;
  for (it->SeekToFirst(); it->Valid(); it->Next(), n++) {
    std::string cur(ExtractUserKey(it->key()));
    if (n) EXPECT_LT(prev, cur);
    prev = cur;
  }
  EXPECT_EQ(n, 2000);
}

TEST(WriteBatch, IterateAndCount) {
  WriteBatch b;
  b.Put("a", "1"); b.Delete("b"); b.Put("c", "3");
  EXPECT_EQ(b.Count(), 3u);
  struct H : WriteBatch::Handler {
    std::string out;
    void Put(std::string_view k, std::string_view v) override { out += "P" + std::string(k) + "=" + std::string(v) + ";"; }
    void Delete(std::string_view k) override { out += "D" + std::string(k) + ";"; }
  } h;
  ASSERT_TRUE(b.Iterate(&h).ok());
  EXPECT_EQ(h.out, "Pa=1;Db;Pc=3;");
  WriteBatch c; c.Put("d", "4");
  WriteBatch::Append(&b, c);
  EXPECT_EQ(b.Count(), 4u);
}

TEST(Bloom, NoFalseNegativesAndLowFalsePositives) {
  std::vector<uint64_t> hashes;
  for (int i = 0; i < 10000; i++) hashes.push_back(Hash64("key" + std::to_string(i)));
  std::string f;
  BloomFilter::Create(hashes, 10, &f);
  for (int i = 0; i < 10000; i++) EXPECT_TRUE(BloomFilter::MayMatch(Hash64("key" + std::to_string(i)), f));
  int fp = 0;
  for (int i = 0; i < 10000; i++) fp += BloomFilter::MayMatch(Hash64("other" + std::to_string(i)), f);
  EXPECT_LT(fp, 200);  // ~1% expected at 10 bits/key
}

TEST(Log, RoundTripAndTornTail) {
  MockFileSystem fs;
  fs.CreateDir("d");
  std::unique_ptr<WritableFile> f;
  ASSERT_TRUE(fs.NewWritableFile("d/x.log", &f).ok());
  LogWriter w(std::move(f));
  ASSERT_TRUE(w.AddRecord("one").ok());
  ASSERT_TRUE(w.AddRecord(std::string(5000, 'z')).ok());
  ASSERT_TRUE(w.AddRecord("three").ok());
  std::string all = fs.ReadAll("d/x.log");
  {
    LogReader r(all);
    std::string_view rec;
    ASSERT_TRUE(r.ReadRecord(&rec)); EXPECT_EQ(rec, "one");
    ASSERT_TRUE(r.ReadRecord(&rec)); EXPECT_EQ(rec.size(), 5000u);
    ASSERT_TRUE(r.ReadRecord(&rec)); EXPECT_EQ(rec, "three");
    EXPECT_FALSE(r.ReadRecord(&rec));
    EXPECT_FALSE(r.truncated_tail());
  }
  {  // torn: cut inside the third record
    LogReader r(all.substr(0, all.size() - 2));
    std::string_view rec;
    ASSERT_TRUE(r.ReadRecord(&rec)); ASSERT_TRUE(r.ReadRecord(&rec));
    EXPECT_FALSE(r.ReadRecord(&rec));
    EXPECT_TRUE(r.truncated_tail());
  }
  {  // flipped byte in the middle record: stops there, prefix intact
    std::string bad = all;
    bad[20] ^= 0x55;
    LogReader r(bad);
    std::string_view rec;
    ASSERT_TRUE(r.ReadRecord(&rec)); EXPECT_EQ(rec, "one");
    EXPECT_FALSE(r.ReadRecord(&rec));
    EXPECT_EQ(r.last_error(), "checksum mismatch");
  }
}

TEST(MockFs, UnsyncedTailIsLostSyncedPrefixSurvives) {
  MockFileSystem fs;
  MockFileSystem::CrashModel m;
  m.keep_all_prob = 0;  // always damage the tail
  fs.set_crash_model(m);
  fs.CreateDir("d");
  std::unique_ptr<WritableFile> f;
  ASSERT_TRUE(fs.NewWritableFile("d/a", &f).ok());
  ASSERT_TRUE(fs.SyncDir("d").ok());
  ASSERT_TRUE(f->Append("durable").ok());
  ASSERT_TRUE(f->Sync().ok());
  ASSERT_TRUE(f->Append(std::string(4000, 'u')).ok());
  fs.CrashNow();
  EXPECT_TRUE(f->Append("x").IsIOError());
  std::mt19937_64 rng(3);
  fs.ApplyCrash(rng);
  std::string got = fs.ReadAll("d/a");
  ASSERT_GE(got.size(), 7u);
  EXPECT_EQ(got.substr(0, 7), "durable");
  EXPECT_LT(got.size(), 4007u);
}

TEST(MockFs, RenameWithoutDirSyncCanBeLost) {
  int lost = 0, kept = 0;
  for (int i = 0; i < 50; i++) {
    MockFileSystem fs;
    fs.CreateDir("d");
    std::unique_ptr<WritableFile> f;
    fs.NewWritableFile("d/tmp", &f);
    f->Append("x"); f->Sync(); f->Close();
    fs.RenameFile("d/tmp", "d/final");
    fs.CrashNow();
    std::mt19937_64 rng(i);
    fs.ApplyCrash(rng);
    if (fs.FileExists("d/final")) kept++; else lost++;
  }
  EXPECT_GT(lost, 0);
  EXPECT_GT(kept, 0);
  // with SyncDir the rename always survives
  for (int i = 0; i < 20; i++) {
    MockFileSystem fs;
    fs.CreateDir("d");
    std::unique_ptr<WritableFile> f;
    fs.NewWritableFile("d/tmp", &f);
    f->Append("x"); f->Sync(); f->Close();
    fs.RenameFile("d/tmp", "d/final");
    fs.SyncDir("d");
    fs.CrashNow();
    std::mt19937_64 rng(i);
    fs.ApplyCrash(rng);
    EXPECT_TRUE(fs.FileExists("d/final"));
    EXPECT_FALSE(fs.FileExists("d/tmp"));
    EXPECT_EQ(fs.ReadAll("d/final"), "x");
  }
}

TEST(RateLimiter, ThrottlesToRate) {
  RateLimiter rl(10 << 20);  // 10 MB/s
  auto t0 = std::chrono::steady_clock::now();
  for (int i = 0; i < 20; i++) rl.Request(256 << 10);  // 5 MB -> ~0.4 s after the 1 MB burst
  double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  EXPECT_GT(secs, 0.3);
  EXPECT_LT(secs, 1.5);
  EXPECT_EQ(rl.total_bytes(), 5u << 20);
}
