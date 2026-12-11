// Node (infinitesp) findings, stated as the behavior the fix must
// deliver. See tests/known_bugs/README.md for the XFAIL contract.
#include <cstdint>
#include <vector>

#include "framework.h"
#include "infinitesp_core.h"
#include "vectors/vectors.h"

using namespace infinitesp_core;

namespace {

std::vector<uint8_t> row4605() {
  return std::vector<uint8_t>(kRow4605_Original, kRow4605_Original + sizeof(kRow4605_Original));
}

}  // namespace

// N1: the Ion v4.79 SYSCTRL row is exactly 35 bytes and the wall
// zero-fills fields a short write does not cover. write_sysctrl_mode_
// feeds the cached row to sysctrl_with_mode after refusing only
// rows of <= 8 bytes, so a truncated cached row becomes a short
// write. The row builder must refuse anything but the full row.
TEST(KB_N1_sysctrl_with_mode_refuses_short_row) {
  std::vector<uint8_t> nine = row4605();
  nine.resize(9);
  CHECK(!sysctrl_with_mode(nine, kModeHeat));

  std::vector<uint8_t> almost = row4605();
  almost.pop_back();  // 34 bytes
  CHECK(!sysctrl_with_mode(almost, kModeHeat));
}

TEST(KB_N1_sysctrl_with_mode_refuses_long_row) {
  std::vector<uint8_t> longer = row4605();
  longer.push_back(0x00);  // 36 bytes: not the known layout either
  CHECK(!sysctrl_with_mode(longer, kModeHeat));
}

// N1 (400A side): comfort rows are a fixed 5 x 7 = 35-byte layout;
// the usability check is a minimum length, so an over-long row is
// accepted and written back whole.
TEST(KB_N1_comfort_row_requires_exact_layout) {
  std::vector<uint8_t> row(kRow400A_20261030, kRow400A_20261030 + sizeof(kRow400A_20261030));
  row.push_back(0x00);
  CHECK(!comfort_row_usable(row, kActivityManual));
}

// N6: freshness uses 32-bit millis(). A stamp that is one full
// millis() cycle (~49.7 days) plus 1 s old looks 1 s old. The fix
// is a 64-bit monotonic clock; this call already passes 64-bit
// values, so it starts passing once the signature takes them.
TEST(KB_N6_stale_stamp_after_millis_wrap_is_not_fresh) {
  uint64_t stamp = 10000;
  uint64_t now = stamp + (uint64_t(1) << 32) + 1000;
  CHECK(!cache_is_fresh(true, now, stamp, 90000));
}
