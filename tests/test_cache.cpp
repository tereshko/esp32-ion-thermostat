// Cache-freshness policy and the pure write guards.
// The freshness scenario below is the c0b9074 regression class:
// a write-through store must update the row's DATA without
// moving its freshness STAMP, or a dead register would look
// fresh forever and the write gates would keep writing from an
// aging row. The FakeCache composes the core's two decisions
// exactly the way InfinitESPComponent::store_register_ and
// register_fresh_ compose them (stamp only when the core says
// the store may stamp; age judged only by the core).
#include <cstdint>
#include <vector>

#include "framework.h"
#include "infinitesp_core.h"

using namespace infinitesp_core;

TEST(cache_stamp_decision) {
  // Only a store of data that arrived in a real bus frame may
  // stamp; a write-through store may not.
  CHECK(cache_stamp_on_store(true));
  CHECK(!cache_stamp_on_store(false));
}

struct FakeCache {
  std::vector<uint8_t> data;
  bool has_stamp{false};
  uint32_t stamp{0};
  void store(const std::vector<uint8_t> &d, bool from_response, uint32_t now_ms) {
    data = d;
    if (cache_stamp_on_store(from_response)) {
      stamp = now_ms;
      has_stamp = true;
    }
  }
  bool fresh(uint32_t now_ms, uint32_t max_age_ms) const {
    return cache_is_fresh(has_stamp, now_ms, stamp, max_age_ms);
  }
};

TEST(cache_write_through_does_not_refresh) {
  FakeCache c;
  const uint32_t kMaxAge = 90000;  // the write gates' 90 s ceiling
  // A real reply stamps the row at t=1000.
  c.store({1, 2, 3}, true, 1000);
  CHECK(c.fresh(1000, kMaxAge));
  CHECK(c.fresh(1000 + kMaxAge, kMaxAge));  // boundary: age == ceiling is fresh
  // Our own write at t=50000 updates the data...
  c.store({9, 9, 9}, false, 50000);
  CHECK_EQ(c.data[0], 9);
  // ...but the stamp is still the reply's: freshness is judged
  // from t=1000, so the row goes stale on the original schedule.
  CHECK(c.fresh(50000, kMaxAge));             // age 49000 from the reply
  CHECK(!c.fresh(1000 + kMaxAge + 1, kMaxAge));  // NOT extended by the write
  // A later real reply re-stamps and freshness restarts.
  c.store({9, 9, 9}, true, 200000);
  CHECK(c.fresh(200000 + kMaxAge, kMaxAge));
  CHECK(!c.fresh(200000 + kMaxAge + 1, kMaxAge));
}

TEST(cache_never_stamped_is_never_fresh) {
  FakeCache c;
  CHECK(!c.fresh(0, 90000));
  c.store({1}, false, 5000);  // write-through before any reply
  CHECK(!c.fresh(5000, 90000));
}

TEST(cache_fresh_wraparound) {
  // Millisecond clocks wrap; the age subtraction must stay
  // correct across the wrap.
  CHECK(cache_is_fresh(true, 0x00000010u, 0xFFFFFFF0u, 60000));  // age 32
  CHECK(!cache_is_fresh(true, 0x00010000u, 0xFFFFFFF0u, 60000));  // age 65552
  CHECK(!cache_is_fresh(false, 1000, 1000, 60000));
}

TEST(guard_bus_health) {
  CHECK(!bus_healthy(UINT32_MAX, 60000));  // never answered
  CHECK(bus_healthy(0, 60000));
  CHECK(bus_healthy(60000, 60000));  // boundary passes
  CHECK(!bus_healthy(60001, 60000));
}

TEST(guard_rate_limit) {
  // No write yet this boot (stamp 0): always allowed.
  CHECK(rate_limit_ok(0, 123456, 10000));
  // Inside the interval: refused; at the interval: allowed.
  CHECK(!rate_limit_ok(10000, 19999, 10000));
  CHECK(rate_limit_ok(10000, 20000, 10000));
  CHECK(rate_limit_ok(10000, 99999, 10000));
  // Across a millisecond-clock wrap.
  CHECK(!rate_limit_ok(0xFFFFFFF6u, 5u, 10000));             // age 15
  CHECK(rate_limit_ok(0xFFFFFFF6u, 0xFFFFFFF6u + 10000u, 10000));  // age exactly 10000
}
