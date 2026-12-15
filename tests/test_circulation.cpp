// Fan circulation ownership state machine
// (infinitesp_core::circ_step). Circulation puts fan LOW on
// the manual slot to top up the hour's blower minutes and owes
// the wall the restore to AUTO; ownership is the only record
// of whose LOW is on the byte. These tests pin the rule the
// 2026-12-07 review bug violated: ownership is dropped ONLY
// when the restore write was verified on the poll read-back
// (R2 — the thermostat.yaml adapter passes write_result=1 to
// the machine only once the wall serves the byte; a merely
// queued write never settles ownership) or the byte no longer
// holds our Low — a refused restore keeps ownership and the
// next tick retries, instead of stranding the wall on Low
// forever.
//
// Two levels: raw circ_step decisions, and a FakeAdapter that
// runs whole ticks exactly the way the thermostat.yaml lambda
// does (decide -> perform at most one write -> settle), with
// the hub write replaced by a scripted accept/refuse.
#include <cstdint>

#include "framework.h"
#include "infinitesp_core.h"

using namespace infinitesp_core;

static int act(CircAction a) { return (int) a; }

// ---- Raw decision phase -------------------------------------

TEST(circ_decision_start_only_from_auto) {
  // Window open, not owned, no call: start only from AUTO.
  CHECK_EQ(act(circ_step(true, kFanAuto, false, false, CircAction::kNone, -1).action),
           act(CircAction::kWriteLow));
  // The wall's own Low/Med/High is never touched.
  CHECK_EQ(act(circ_step(true, kFanLow, false, false, CircAction::kNone, -1).action),
           act(CircAction::kNone));
  CHECK_EQ(act(circ_step(true, kFanMed, false, false, CircAction::kNone, -1).action),
           act(CircAction::kNone));
  CHECK_EQ(act(circ_step(true, kFanHigh, false, false, CircAction::kNone, -1).action),
           act(CircAction::kNone));
  // Row not cached yet: no decision.
  CHECK_EQ(act(circ_step(true, -1, false, false, CircAction::kNone, -1).action),
           act(CircAction::kNone));
}

TEST(circ_decision_no_start_when_call_or_window_closed) {
  CHECK_EQ(act(circ_step(true, kFanAuto, false, true, CircAction::kNone, -1).action),
           act(CircAction::kNone));
  CHECK_EQ(act(circ_step(false, kFanAuto, false, false, CircAction::kNone, -1).action),
           act(CircAction::kNone));
}

TEST(circ_decision_owned_keeps_circulating_or_waits_out_call) {
  // Window still open: keep circulating, no action.
  CHECK_EQ(act(circ_step(true, kFanLow, true, false, CircAction::kNone, -1).action),
           act(CircAction::kNone));
  // A call drives the blower: keep ownership and wait, even
  // with the window closed — the stop waits for the call.
  CHECK_EQ(act(circ_step(false, kFanLow, true, true, CircAction::kNone, -1).action),
           act(CircAction::kNone));
  CHECK_EQ(act(circ_step(true, kFanLow, true, true, CircAction::kNone, -1).action),
           act(CircAction::kNone));
}

TEST(circ_decision_stop_paths) {
  // Window closed, our Low still on the byte: write AUTO.
  CHECK_EQ(act(circ_step(false, kFanLow, true, false, CircAction::kNone, -1).action),
           act(CircAction::kWriteAuto));
  // Window closed, byte already off our Low (AUTO/Med/High):
  // nothing to write, ownership simply ends.
  CHECK_EQ(act(circ_step(false, kFanAuto, true, false, CircAction::kNone, -1).action),
           act(CircAction::kRelease));
  CHECK_EQ(act(circ_step(false, kFanMed, true, false, CircAction::kNone, -1).action),
           act(CircAction::kRelease));
  CHECK_EQ(act(circ_step(false, kFanHigh, true, false, CircAction::kNone, -1).action),
           act(CircAction::kRelease));
}

// ---- Raw settlement phase -----------------------------------

TEST(circ_settlement_start) {
  // Accepted start claims ownership.
  CHECK_EQ(act(circ_step(true, kFanLow, false, false, CircAction::kWriteLow, 1).action),
           act(CircAction::kClaim));
  // Refused start: no ownership, no refusal flag (that flag is
  // stop-only).
  CircDecision d = circ_step(true, kFanAuto, false, false, CircAction::kWriteLow, 0);
  CHECK_EQ(act(d.action), act(CircAction::kNone));
  CHECK(!d.stop_refused);
}

TEST(circ_settlement_stop) {
  // Accepted stop releases ownership.
  CHECK_EQ(act(circ_step(false, kFanAuto, true, false, CircAction::kWriteAuto, 1).action),
           act(CircAction::kRelease));
  // THE FIX: a refused stop keeps ownership — no release, and
  // the refusal is flagged so the adapter logs the retry.
  CircDecision d = circ_step(false, kFanLow, true, false, CircAction::kWriteAuto, 0);
  CHECK_EQ(act(d.action), act(CircAction::kNone));
  CHECK(d.stop_refused);
}

// ---- Whole ticks through a fake adapter ----------------------

// Mirrors the thermostat.yaml adapter loop: per tick, run the
// machine, perform the write it asks for against a scripted
// guard verdict, settle, apply claim/release to the flag. An
// accepted write moves the byte (the component's write-through
// cache does the same); a refused one leaves it.
struct FakeAdapter {
  bool owned{false};
  int fan{kFanAuto};
  bool write_ok{true};
  int writes{0};
  int last_write{-1};
  bool stop_refused_seen{false};

  void tick(bool window_active, bool call_active) {
    CircAction pending = CircAction::kNone;
    int write_result = -1;
    for (int i = 0; i < 4; i++) {
      CircDecision d = circ_step(window_active, fan, owned, call_active, pending, write_result);
      if (d.action == CircAction::kWriteLow || d.action == CircAction::kWriteAuto) {
        writes++;
        last_write = (d.action == CircAction::kWriteLow) ? kFanLow : kFanAuto;
        write_result = write_ok ? 1 : 0;
        if (write_ok)
          fan = last_write;
        pending = d.action;
        continue;
      }
      if (d.action == CircAction::kClaim)
        owned = true;
      if (d.action == CircAction::kRelease)
        owned = false;
      if (d.stop_refused)
        stop_refused_seen = true;
      break;
    }
  }
};

TEST(circ_tick_start_ok_claims_ownership) {
  FakeAdapter a;
  a.tick(true, false);
  CHECK(a.owned);
  CHECK_EQ(a.fan, kFanLow);
  CHECK_EQ(a.writes, 1);
  CHECK_EQ(a.last_write, kFanLow);
}

TEST(circ_tick_start_refused_no_ownership) {
  FakeAdapter a;
  a.write_ok = false;
  a.tick(true, false);
  CHECK(!a.owned);
  CHECK_EQ(a.fan, kFanAuto);
  CHECK_EQ(a.writes, 1);  // attempted, refused by the guard
  // Next tick with the guard healthy retries the start.
  a.write_ok = true;
  a.tick(true, false);
  CHECK(a.owned);
  CHECK_EQ(a.fan, kFanLow);
}

TEST(circ_tick_stop_ok_releases_ownership) {
  FakeAdapter a;
  a.owned = true;
  a.fan = kFanLow;
  a.tick(false, false);  // window closed: end of circulation
  CHECK(!a.owned);
  CHECK_EQ(a.fan, kFanAuto);
  CHECK_EQ(a.writes, 1);
  CHECK_EQ(a.last_write, kFanAuto);
}

TEST(circ_tick_stop_refused_keeps_ownership_and_retries) {
  FakeAdapter a;
  a.owned = true;
  a.fan = kFanLow;
  a.write_ok = false;  // rate limit / stale cache / dead bus
  a.tick(false, false);
  // Ownership survives the refusal; the wall still runs Low.
  CHECK(a.owned);
  CHECK_EQ(a.fan, kFanLow);
  CHECK(a.stop_refused_seen);
  // Next tick retries the stop and, once accepted, releases.
  a.write_ok = true;
  a.tick(false, false);
  CHECK(!a.owned);
  CHECK_EQ(a.fan, kFanAuto);
  CHECK_EQ(a.writes, 2);
}

TEST(circ_tick_stop_byte_already_moved_releases_without_write) {
  FakeAdapter a;
  a.owned = true;
  a.fan = kFanAuto;  // someone already restored it / byte moved
  a.tick(false, false);
  CHECK(!a.owned);
  CHECK_EQ(a.writes, 0);  // no write was issued at all
}

TEST(circ_tick_restored_ownership_stops_at_window_end) {
  // The ownership flag is persisted: after a reboot in the
  // middle of a circulation window it comes back true with
  // our Low still on the byte. The machine cannot tell it
  // apart from live ownership — and must not need to.
  FakeAdapter a;
  a.owned = true;  // restored from preferences after reboot
  a.fan = kFanLow;
  // Window still open after the reboot: circulation simply
  // continues under the restored ownership.
  a.tick(true, false);
  CHECK(a.owned);
  CHECK_EQ(a.writes, 0);
  // Window ends: the normal stop restores AUTO and releases.
  a.tick(false, false);
  CHECK(!a.owned);
  CHECK_EQ(a.fan, kFanAuto);
  CHECK_EQ(a.writes, 1);
  CHECK_EQ(a.last_write, kFanAuto);
}
