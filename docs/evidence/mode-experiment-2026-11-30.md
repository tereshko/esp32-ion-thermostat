# Mode experiment — session 1 (2026-11-30)

First live session of the mode-byte hunt (plan step 4, test T-4):
register dumps of the wall control in every system mode, taken
through the node's console as live bus reads from the diagnostic
address, one dump per state — Off, Heat, Fan Only, Off again
(the repeat is the noise baseline), Cool, Auto. A seventh dump
followed a setpoint-only change inside Cool.

Method notes:

- The control serves only part of the 88-register dump set to
  diagnostic reads (17–27 usable rows per dump, varying run to
  run). The core blocks — 400A, 3B02, the 49xx SYSCTRL rows and
  the 03xx rows — answered in nearly every dump, so cross-state
  comparison is valid over the answered subset.
- One setpoint-writing automation on the node was found enabled
  before the session and switched off, so nothing but the
  operator's hand moved setpoints during the dumps.

Findings:

1. **3B02 read at the control's address is all zeros in every
   state.** The 3B02[22] mode candidate is closed.
2. **The 400A manual row tracks the operator's hand exactly**
   (heat 70→72 in Heat; cool 83→76 in Cool). Byte 30 (manual
   fan) stayed 0 in all states, including Fan Only — the
   fan-only selection does not land in the manual row's fan
   byte.
3. **No single clean mode byte exists in the served set.**
   Nothing in the answered registers takes a distinct value per
   mode while staying put between the two Off dumps.
4. **Strongest signal — a cooling-armed pattern in 490A.**
   Seven cells at offsets 40, 44, …, 64 hold 72 in Off, Heat
   and Fan Only, and 180 in Cool and Auto. 4903[65] moves with
   the same family split (A6 → 98). The split is exactly
   {cooling off} vs {cooling armed}; the cells do not separate
   Cool from Auto, nor Off/Heat/Fan Only from each other.
5. **The 490A cells are not a setpoint mirror.** In a follow-up
   dump the cool setpoint was changed 76 → 72 inside Cool; the
   cells stayed 180. They encode state, not the setpoint value.
6. **The manual slot re-seeds on mode changes.** After the
   Auto → Cool transition the manual heat byte read 70 again
   (the value seeded from the active activity), where 72 had
   been set by hand in Heat earlier — the documented
   re-seed-on-entry behaviour, observed live once more.
7. **HA → wall writes verified on the bus.** A cool setpoint
   changed in Home Assistant (75) was read back from the
   control's stored 400A row by an independent bus read —
   heat 70 / cool 75 — not merely displayed by HA.

Open after session 1: what writes the 490A cells (firmware-side
question — which table builder, driven by which internal
state), and whether a writable form of the mode exists anywhere
in the served set at all. The demand frames the control sends
the equipment remain the only proven on-wire mode consequence.
