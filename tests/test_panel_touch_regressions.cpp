#include "framework.h"
#include "../panel-fw/src/panel_touch.h"

using panel_touch::Contact;
using panel_touch::Filter;
using panel_touch::Sample;
using panel_touch::TapGate;

TEST(panel_touch_accepts_jitter_but_rejects_swipes_at_the_threshold) {
  for (const int dy : {-9, -8, 8, 9}) {
    TapGate gate;
    gate.update({10, 100, 150, true, false}, false);
    gate.update({18, 100, static_cast<uint16_t>(150 + dy), true, false}, false);
    gate.update({26, 100, 150, true, false}, false);
    gate.update({34, 100, 150, false, false}, false);
    CHECK(gate.allowed() == (dy == -8 || dy == 8));
  }
}

TEST(panel_touch_bus_errors_cancel_a_press_until_the_finger_lifts) {
  Filter filter;
  TapGate gate;
  Sample out{};
  for (uint32_t at : {10u, 18u, 26u}) {
    CHECK(filter.update(Contact::Down, at, 100, 150, out));
    gate.update(out, false);
  }
  for (uint32_t at : {34u, 42u, 50u, 58u, 66u})
    CHECK(!filter.update(Contact::Error, at, 0, 0, out));
  CHECK(filter.update(Contact::Error, 74, 0, 0, out));
  CHECK(out.cancelled);
  gate.update(out, false);
  CHECK(!gate.allowed());
  CHECK(!filter.update(Contact::Down, 82, 100, 150, out));
  CHECK(!filter.update(Contact::Up, 90, 0, 0, out));
  CHECK(!filter.update(Contact::Up, 98, 0, 0, out));
  CHECK(filter.update(Contact::Down, 106, 100, 150, out));
  CHECK(out.pressed && !out.cancelled);
}
