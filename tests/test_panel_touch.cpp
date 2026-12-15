#include "framework.h"
#include "../panel-fw/src/panel_touch.h"

using panel_touch::Contact;
using panel_touch::Filter;
using panel_touch::Sample;
using panel_touch::TapGate;

namespace {
void sample(Filter &filter, TapGate &gate, Contact contact, uint32_t at,
            uint16_t y, bool in_motion = false) {
  Sample out{};
  if (filter.update(contact, at, 100, y, out)) gate.update(out, in_motion);
}

void lift(Filter &filter, TapGate &gate, uint32_t at) {
  sample(filter, gate, Contact::Up, at, 0);
  sample(filter, gate, Contact::Up, at + 8, 0);
}
}

TEST(panel_touch_tap_can_open_a_row_after_a_stable_press) {
  Filter filter;
  TapGate gate;
  sample(filter, gate, Contact::Down, 10, 150);
  sample(filter, gate, Contact::Down, 18, 151);
  sample(filter, gate, Contact::Down, 26, 150);
  lift(filter, gate, 34);
  CHECK(gate.allowed());
}

TEST(panel_touch_short_contact_does_not_open_a_row) {
  Filter filter;
  TapGate gate;
  sample(filter, gate, Contact::Down, 10, 150);
  sample(filter, gate, Contact::Down, 18, 150);
  lift(filter, gate, 26);
  CHECK(!gate.allowed());
}

TEST(panel_touch_flick_in_either_direction_stays_rejected_after_return) {
  for (const int direction : {-1, 1}) {
    Filter filter;
    TapGate gate;
    sample(filter, gate, Contact::Down, 10, 150);
    sample(filter, gate, Contact::Down, 18, 150 + direction * 12);
    sample(filter, gate, Contact::Down, 26, 150);
    lift(filter, gate, 34);
    CHECK(!gate.allowed());
  }
}

TEST(panel_touch_first_tap_stops_inertia_and_next_tap_can_open_row) {
  Filter filter;
  TapGate gate;
  sample(filter, gate, Contact::Down, 10, 150, true);
  sample(filter, gate, Contact::Down, 18, 150);
  sample(filter, gate, Contact::Down, 26, 150);
  lift(filter, gate, 34);
  CHECK(!gate.allowed());
  sample(filter, gate, Contact::Down, 60, 150);
  sample(filter, gate, Contact::Down, 68, 150);
  sample(filter, gate, Contact::Down, 76, 150);
  lift(filter, gate, 84);
  CHECK(gate.allowed());
}

TEST(panel_touch_release_bounce_and_cancellation) {
  Filter filter;
  TapGate gate;
  sample(filter, gate, Contact::Down, 10, 150);
  sample(filter, gate, Contact::Up, 18, 0);
  sample(filter, gate, Contact::Down, 26, 150);
  sample(filter, gate, Contact::Down, 34, 150);
  CHECK(!gate.allowed());
  Sample cancelled{};
  filter.cancel(42, cancelled);
  gate.update(cancelled, false);
  CHECK(!gate.allowed());
  sample(filter, gate, Contact::Down, 50, 150);
  CHECK(!gate.allowed());
  lift(filter, gate, 58);
  sample(filter, gate, Contact::Down, 74, 150);
  sample(filter, gate, Contact::Down, 82, 150);
  sample(filter, gate, Contact::Down, 90, 150);
  lift(filter, gate, 98);
  CHECK(gate.allowed());
}
