#include <gtest/gtest.h>

#include "lsm/internal_key.h"
#include "lsm/mock_fs.h"
#include "table.h"

using namespace lsm;

static std::string K(int i, uint64_t seq = 1, ValueType t = kTypeValue) {
  char b[32];
  std::snprintf(b, sizeof(b), "key%06d", i);
  return MakeInternalKey(b, seq, t);
}

class TableTest : public ::testing::Test {
 protected:
  void Build(int n, size_t block_size = 256) {
    opts.block_size = block_size;
    fs.CreateDir("d");
    std::unique_ptr<WritableFile> f;
    ASSERT_TRUE(fs.NewWritableFile("d/1.sst", &f).ok());
    TableBuilder b(opts, f.get(), nullptr);
    for (int i = 0; i < n; i++) b.Add(K(i), "val" + std::to_string(i));
    ASSERT_TRUE(b.Finish().ok());
    size = b.FileSize();
    f->Close();
    std::unique_ptr<RandomAccessFile> r;
    ASSERT_TRUE(fs.NewRandomAccessFile("d/1.sst", &r).ok());
    ASSERT_TRUE(TableReader::Open(opts, std::move(r), 1, size, &cache, &table).ok());
  }
  MockFileSystem fs;
  Options opts;
  BlockCache cache{1 << 20};
  uint64_t size = 0;
  std::unique_ptr<TableReader> table;
};

TEST_F(TableTest, IterateAndGet) {
  Build(1000);
  EXPECT_GT(table->num_data_blocks(), 10u);
  auto it = table->NewIterator(ReadOptions());
  int n = 0;
  for (it->SeekToFirst(); it->Valid(); it->Next(), n++) {
    EXPECT_EQ(it->key(), K(n));
    EXPECT_EQ(it->value(), "val" + std::to_string(n));
  }
  EXPECT_EQ(n, 1000);
  EXPECT_TRUE(it->status().ok());
  it->Seek(K(500));
  ASSERT_TRUE(it->Valid()); EXPECT_EQ(it->key(), K(500));
  it->Seek(K(500, 0));  // older than any version -> next key
  ASSERT_TRUE(it->Valid()); EXPECT_EQ(it->key(), K(501));
  it->Seek(K(2000));
  EXPECT_FALSE(it->Valid());
  for (int i : {0, 1, 499, 500, 999}) {
    bool found; std::string fk, v;
    LookupKey lk("key" + std::string(6 - std::to_string(i).size(), '0') + std::to_string(i), 100);
    ASSERT_TRUE(table->InternalGet(ReadOptions(), lk.internal_key(), lk.user_key(), &found, &fk, &v).ok());
    ASSERT_TRUE(found);
    EXPECT_EQ(fk, K(i)); EXPECT_EQ(v, "val" + std::to_string(i));
  }
  // bloom filter: no false negatives, ~1% false positives at 10 bits/key
  int fp = 0;
  for (int i = 0; i < 1000; i++) fp += table->KeyMayMatch("nope" + std::to_string(i));
  EXPECT_LT(fp, 40);
  EXPECT_TRUE(table->KeyMayMatch("key000007"));
  uint64_t misses_before = cache.misses();
  int found_count = 0;
  for (int i = 0; i < 1000; i++) {
    bool found; std::string fk, v;
    LookupKey missing("nope" + std::to_string(i), 100);
    ASSERT_TRUE(table->InternalGet(ReadOptions(), missing.internal_key(), missing.user_key(), &found, &fk, &v).ok());
    if (found) { found_count++; EXPECT_NE(ExtractUserKey(fk), missing.user_key()); }
  }
  EXPECT_LT(found_count, 40);                          // only bloom false positives reach a block
  EXPECT_LE(cache.misses() - misses_before, 40u);
}

TEST_F(TableTest, BlockCacheHits) {
  Build(1000);
  uint64_t m0 = cache.misses();
  auto it = table->NewIterator(ReadOptions());
  for (it->SeekToFirst(); it->Valid(); it->Next()) {}
  uint64_t m1 = cache.misses();
  EXPECT_EQ(m1 - m0, table->num_data_blocks());
  auto it2 = table->NewIterator(ReadOptions());
  for (it2->SeekToFirst(); it2->Valid(); it2->Next()) {}
  EXPECT_EQ(cache.misses(), m1);
  EXPECT_GE(cache.hits(), table->num_data_blocks());
}

TEST_F(TableTest, CorruptBlockIsDetected) {
  Build(200);
  std::string raw = fs.ReadAll("d/1.sst");
  raw[10] ^= 0xff;
  std::unique_ptr<WritableFile> f;
  fs.NewWritableFile("d/2.sst", &f);
  f->Append(raw); f->Close();
  std::unique_ptr<RandomAccessFile> r;
  fs.NewRandomAccessFile("d/2.sst", &r);
  std::unique_ptr<TableReader> t2;
  ASSERT_TRUE(TableReader::Open(opts, std::move(r), 2, raw.size(), nullptr, &t2).ok());
  auto it = t2->NewIterator(ReadOptions());
  it->SeekToFirst();
  EXPECT_FALSE(it->Valid());
  EXPECT_TRUE(it->status().IsCorruption());
  // truncated file: footer missing
  std::unique_ptr<WritableFile> f3;
  fs.NewWritableFile("d/3.sst", &f3);
  f3->Append(raw.substr(0, raw.size() - 10)); f3->Close();
  std::unique_ptr<RandomAccessFile> r3;
  fs.NewRandomAccessFile("d/3.sst", &r3);
  std::unique_ptr<TableReader> t3;
  EXPECT_TRUE(TableReader::Open(opts, std::move(r3), 3, raw.size() - 10, nullptr, &t3).IsCorruption());
}
