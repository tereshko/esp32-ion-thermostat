#include "framework.h"
#include "register_cache.h"
#include "traffic_table.h"

using namespace esphome::infinitesp;

TEST(node_cache_preserves_confirmation_time_across_write_through) {
  RegisterCache cache;
  CHECK(find_register(cache, 0x20, 0x400A) == nullptr);
  CHECK(cache.empty());
  auto &reg = cache[0x20][0x400A];
  reg.data = {68, 73};
  CHECK(!reg.fresh(0, 500));
  CHECK_EQ(reg.age_ms(0), UINT32_MAX);
  reg.stamp(0);
  CHECK(reg.fresh(500, 500));
  reg.data = {76, 81};
  CHECK(!reg.fresh(501, 500));
  CHECK_EQ(reg.age_ms(501), 501);
  CHECK(find_register(cache, 0x20, 0x400A) == &reg);
  CHECK(find_register(cache, 0x21, 0x400A) == nullptr);
  CHECK(find_register(cache, 0x20, 0x400B) == nullptr);
  CHECK_EQ(cache.size(), 1);
  CHECK_EQ(cache.at(0x20).size(), 1);
}

TEST(node_cache_monotonic_stamp_survives_millis_wrap) {
  CachedRegister reg;
  reg.stamp(UINT32_MAX - 5);
  const uint64_t now = uint64_t{UINT32_MAX} + 5;
  CHECK_EQ(reg.age_ms(now), 10);
  CHECK(reg.fresh(now, 10));
  CHECK(!reg.fresh(now, 9));
  CHECK(!reg.fresh(0, 10));
  CHECK_EQ(reg.age_ms(now + UINT32_MAX), UINT32_MAX - 1);
}

TEST(node_traffic_counts_are_sorted_by_full_key) {
  TrafficTable table;
  table.record(2, 1, 1, 1);
  table.record(1, 2, 1, 1);
  table.record(1, 1, 2, 1);
  table.record(1, 1, 1, 2);
  table.record(1, 1, 1, 1);
  table.record(1, 1, 1, 2);
  CHECK_EQ(table.size(), 5);
  const auto *entries = table.begin();
  CHECK_EQ(entries[0].reg_key, 1);
  CHECK_EQ(entries[1].reg_key, 2);
  CHECK_EQ(entries[1].count, 2);
  CHECK_EQ(entries[2].func, 2);
  CHECK_EQ(entries[3].dst, 2);
  CHECK_EQ(entries[4].src, 2);
}

TEST(node_traffic_limit_preserves_existing_keys) {
  TrafficTable table;
  for (unsigned i = 256; i > 0; --i) table.record(0x20, 0x92, 6, i);
  table.record(0x20, 0x92, 6, 0);
  table.record(0x20, 0x92, 6, 257);
  table.record(0x20, 0x92, 6, 128);
  CHECK_EQ(table.size(), 256);
  unsigned key = 1;
  for (const auto &entry : table) {
    CHECK_EQ(entry.reg_key, key);
    CHECK_EQ(entry.count, key == 128 ? 2 : 1);
    ++key;
  }
}

TEST(node_traffic_count_saturates_without_wrapping) {
  TrafficTable table;
  for (unsigned i = 0; i < TrafficTable::MAX_COUNT + 2; ++i) table.record(1, 2, 3, 4);
  CHECK_EQ(table.begin()->count, 0xFFFFFF);
  CHECK_EQ(table.begin()->func, 3);
}
