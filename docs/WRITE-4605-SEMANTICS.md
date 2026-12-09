# Write semantics of table 4605 and its full field map (Ion v4.79)

Date: 2026-12-01. Static analysis of the thermostat firmware image
(Ghidra decompilation + a full parse of both register directories in
the image), cross-checked against every bus capture in the project.
Companion to `firmware-analysis/` (the image map),
`THERMOSTAT-PROTOCOL-MAP.md` (the register map) and `../TESTING.md`
(the live mode-write test of the same day).

Question this answers: table 4605 (the system-mode table) could not be
read by the node's diagnostic read at the time, so read-modify-write
looked impossible. What happens if you write blind, or with a short
frame — and can the write row be constructed without a read?

## Summary

1. **There is no frame-length check anywhere in the write chain.** A
   short frame is accepted. Members the frame does not cover are not
   skipped and not preserved — the store **writes them as zeros**. A
   frame with 9 data bytes writes rows 0..8 from the frame and zeroes
   the other 13 fields of the table.
2. **The 4605 field map is fully recovered** (22 DIR-A members, 35-byte
   row) — §2. The mode byte is row[8] → field-store offset 0x14.
   Neighbouring fields are identified by their dictionary descriptors
   (ranges and factory defaults); their semantics, except for 0x14
   (mode) and 0x1B (changeover delay), are **not** established.
3. **No field of 4605 is mirrored in any other table** — verified over
   all 243 DIR-A members and all 200 DIR-C records. But 4605 itself
   **is** present in DIR-C (record #81, 23 members, row size 35) and
   is fully served on the read path by the code. No static blocker to
   reading it exists; the live read silence is not explained by the
   thermostat's code (§3).
4. **Format conversion is a no-op in this firmware, for every
   format.** The converter behind format 0x3A (and all others) is an
   empty stub. A byte written lands in the field store exactly as
   sent (§4).
5. **Constructing the row without reading it is not safe** (§5):
   ~13–21 live configuration fields would have to be invented or
   zeroed. The only correct source of the row is reading 4605 itself
   through the DIR-C serve path.

## 1. The store: `FUN_180a8454` (Q1)

### 1.1 The chain, and the missing length check

The dispatcher (`FUN_180a4da6`, function-0x0C branch) runs a
gatekeeper, then the store:

```c
cVar6 = FUN_180a8af8(reg, sub, 0xc, acStack_18);        // gatekeeper
if (cVar6 == 0) → FUN_180a49a8(..., 5);                  // reject: job kind 5
else {
  uVar5 = FUN_180a8454(reg, sub, rxbuf + 0xb, len_byte); // store
  if (uVar5 & 0xff) → FUN_180a49a8(..., 4);              // job kind 4
}
```

The gatekeeper `FUN_180a8af8` for function 0x0C does only a DIR-A
lookup (`FUN_180a6d42`) and checks the table's write bit. It never
receives, and never checks, the frame length. The store's `param_4`
is the frame's length byte; per the reply builder (`FUN_180a44ee`),
`param_4 − 3` is the number of row-data bytes in the frame. No
comparison of frame length against the 35-byte row size exists in the
gatekeeper, the dispatcher, or the store.

### 1.2 The store loop: every member, unconditionally

```c
idx = FUN_180a6d42(class, table, &kind);
if (idx == 0xffff || (DIRA[idx*8+2] & 2) == 0) return false;
first = *(u16*)(DIRA + idx*8 + 4);  count = DIRA[idx*8 + 6];
lock();
for (m = first; m < first + count; m++) {
  desc = MEMBERS_A + m*0x10;                    // 16-byte descriptor
  if (*(int*)(desc+0) == 0 && (desc[0xb]&1) == 0) { ok = false; continue; }
  beyond = (len_byte - 3) < ((desc[8] - 3) + desc[9]);   // member end past frame end?
  r = FUN_180a757a(*(u32*)(desc+0),              // target: FS offset or RAM address
                   frame + desc[8] - 3,          // source in frame
                   desc[9],                      // member size
                   desc[0xb] & 1,                // kind: 1 = field-store, 0 = RAM
                   beyond,                       // "past end of frame" flag
                   desc[0xc]);                   // format
  ok &= r;
  ... callbacks (never fire for 4605: all members have cb=0, flags=0x01) ...
}
unlock();
```

Iteration covers **all** members of the table from DIR-A, regardless
of frame length.

### 1.3 What the `beyond` flag does: zeroing, not skipping

`FUN_180a757a` is the single member-write primitive, used by the store
and by the thermostat's internal write path:

```c
int FUN_180a757a(target, src, size, kind, beyond, fmt) {
  byte local[256];
  if (beyond == 0) memcpy(local, src, size);
  else             memset(local, 0, size);          // zero-fill — verified in code
  FUN_180a7500(local, size, fmt);                   // conversion — no-op, §4
  if (kind == 0) { /* RAM: *target = local[0], or memcpy(target, local, size) */ }
  else           FUN_181592e4(target /*FS offset*/, local, size);  // FS setter
}
```

Consequences:

- A member fully covered by the frame is written from the frame.
- A member covered **partially** or not at all is written **as zeros,
  in full** — partial data is never used; the flag is computed from
  the member's end: `(len−3) < (off−3)+size`.
- Payload bytes that belong to no member (for 4605 in DIR-A: row[27])
  are ignored on write. Frame bytes past the row are ignored.
- For 4605, all 22 members have target ≠ 0 and kind = 1
  (field-store), so the "skip member" branch never fires: all 22 are
  written on every write.

(For contrast: the thermostat's *internal* write path `FUN_180a7688`
has extra partial-append logic, `FUN_180a764a`. The bus store
`FUN_180a8454` does not.)

### 1.4 What a 9-byte frame would do

Covered (member end ≤ 9): rows 0..8 — FS 0x1A, 0x1B, 0x1E, 0x1F, 0x20,
0x21, 0x1C, 0x15, **0x14** — written from the frame (values that would
still have to come from somewhere; §5).

Zeroed: FS 0x22 (row 9), FS 0x6B5 (8 bytes, rows 10..17), FS 0x36
(row 18), FS 0x6FC..0x703 (rows 19..26), FS 0x5D (6 bytes, rows
28..33), FS 0xFE4 (row 34).

## 2. Full member map of table 4605 (Q2)

Source: DIR-A at 0x182C1440 (record #50: first=99, count=22,
flags=3); member descriptors in array A at 0x182C1730, 16 bytes each:
`{u32 target; u32 callback; u8 offset; u8 size; u8 _; u8 flags; u8 fmt; …}`.
The descriptor offset is in frame coordinates; the row offset is
offset − 3. All members have flags=0x01 (kind = field-store) and
callback=0.

The "dictionary" column is from the Clarinox dictionary descriptors
(keyed by FS offset): range, scale and **factory default** — *not* the
current value.

| Row | Member | FS field | Size | fmt | Dictionary: range / default | What it is |
|---|---|---|---|---|---|---|
| 0 | m101 | 0x1A | 1 | 0x01 | 0..1 / 1 | not established (seeded together with 0x14 by `FUN_181ddfc0`) |
| 1 | m102 | 0x1B | 1 | 0x01 | 5..120, step 5 / 30 | **changeover delay, minutes** (stage S: AEC4 ← field 0x1B, ×60 in `FUN_1815dfb0`) |
| 2 | m103 | 0x1E | 1 | 0x02 | no descriptor | not established |
| 3 | m104 | 0x1F | 1 | 0x02 | no descriptor | not established |
| 4 | m105 | 0x20 | 1 | 0x01 | 4..6, scale 2 / 4 | not established |
| 5 | m106 | 0x21 | 1 | 0x01 | 0..9, scale 3 / 0 | not established |
| 6 | m108 | 0x1C | 1 | 0x1E | 0..255 / 0xFF | not established |
| 7 | m99 | 0x15 | 1 | 0x01 | 0..6 / 2 | not established |
| **8** | **m100** | **0x14** | **1** | **0x3A** | **0..4 / 0** | **MODE: 0 auto / 1 heat / 2 cool / 3 off / 4 fan-only** |
| 9 | m107 | 0x22 | 1 | 0x01 | 0..90, scale 90 / 90 | not established |
| 10..17 | m109 | 0x6B5 | 8 | 0x02 | no descriptor | not established |
| 18 | m110 | 0x36 | 1 | 0x00 | 0..1 / 0 | not established |
| 19 | m111 | 0x6FC | 1 | 0x01 | 0..105 / 0 | not established |
| 20 | m112 | 0x6FD | 1 | 0x00 | 0..1 / 1 | not established |
| 21 | m113 | 0x6FE | 1 | 0x01 | 1..12 / 3 | not established |
| 22 | m114 | 0x6FF | 1 | 0x01 | 1..5 / 2 | not established |
| 23 | m115 | 0x700 | 1 | 0x01 | 0..6 / 0 | not established |
| 24 | m116 | 0x701 | 1 | 0x01 | 1..12 / 11 | not established |
| 25 | m117 | 0x702 | 1 | 0x01 | 1..5 / 1 | not established |
| 26 | m118 | 0x703 | 1 | 0x01 | 0..6 / 0 | not established |
| 27 | — | — | — | — | — | **hole in DIR-A**: ignored on write; in the serve image (DIR-C member #303, kind=RAM) filled from RAM 0xFFF842AB |
| 28..33 | m119 | 0x5D | 6 | 0x01 | 0..99 / 60,60,60,60,60,60 | not established |
| 34 | m120 | 0xFE4 | 1 | 0x01 | 0..255 / 0 | not established |

Row size is 35 bytes (matches rowsize=0x23 in the DIR-C record). The
1..12 ranges at fields 0x6FE and 0x701 hint at a calendar field group;
that is **not proven** and is not stated as fact.

## 3. Current values: no mirrors, but the table is readable (Q3)

### 3.1 No mirrors in the serve set — proven by full enumeration

Both directories were parsed in full:

- DIR-A at 0x182C1440: 94 slots, 93 tables, exactly 72 with the write
  bit, 243 members (array A at 0x182C1730).
- DIR-C at 0x182BBD58: 200 records × 10 bytes (array B at
  0x182BC5D8), lookup via `FUN_180a6c84` through the index at
  0x182BC528.

The FS offsets of the 4605 fields (0x14, 0x15, 0x1A, 0x1B, 0x1C,
0x1E, 0x1F, 0x20, 0x21, 0x22, 0x36, 0x5D, 0x6B5, 0x6FC..0x703, 0xFE4)
with kind=field-store occur **only in table 4605 itself** — not in
4903/4908/4909, not in the 400A family, not in the 03xx tables,
nowhere else in either directory. There is no second source for the
current values inside the table system.

### 3.2 But 4605 itself is served on reads — no code blocker exists

Table 4605 **is present in DIR-C**: record #81
(`46 05 03 00 011A 17 0000 23`): first=282, count=23, rowsize=35.
Its serve map (members #282..#304 of array B) matches DIR-A on every
field (same FS targets, offsets, sizes, formats), plus member #303 —
the RAM byte 0xFFF842AB at row 27, which DIR-A does not have.

Read path: dispatcher function 0x0B → gatekeeper `FUN_180a8af8`
(DIR-C lookup `FUN_180a6c84` — 4605 is found) → job kind 3 queued
(`FUN_180a49a8`; the intermediate check `FUN_180a4d9e` is a stub
returning 1) → reply builder `FUN_180a44ee` (kind 3) → serve walker
`FUN_180a7eb0` → per member `FUN_180a7e20` → FS getter
`FUN_1815927c`:

```c
undefined4 FUN_1815927c(uint off, buf, uint len, char notify) {
  if (off < fssize && len < fssize && off + len <= fssize) {
    lock; memcpy(buf, fsbase + off, len); if (notify) hook(off, len, buf); unlock;
    return 0;   // success
  }
  return 1;     // range error
}
```

FS members are served normally on this path (return polarity agrees:
0 = success for both the getter and the setter `FUN_181592e4`). The
only check that could kill a whole reply is the range check against
the runtime field-store size: if the size were ≤ 0xFE4, the member at
FS 0xFE4 would fail the walker and suppress the entire reply. But by
construction the field store is larger: directory members target up
to 0x1FE0+1 and dictionary keys reach 0x1FFE, so the size is
≥ 0x1FE1 and offset 0xFE4 is safely inside. (The runtime size value
itself is not statically readable — marked unproven in the strict
sense, but the indirect bounds are unambiguous.)

**Conclusion (Q3):** the current values of all 4605 fields come from
reading 4605 itself via the DIR-C serve path. The starting premise
"the row cannot be read" is **not supported by the thermostat's
code**: no static blocker exists. The live `REG? 20 4605` silence in
that test session coincided in time with degradation of the
diagnostic path on the *node* side (in the same window, registers
known to be served also stopped answering, and the node then crashed
for an unrelated reason in the RX-log path — see
`STATUS-AND-PLAN.md`). No cause on the thermostat side was found, and
none is visible in the code. Practical step (outside this analysis):
repeat the 4605 read in a clean session.

The factory defaults in §2 are **not** current values: after
commissioning, fields change per equipment (e.g. the narrow ranges at
0x20/0x21 look equipment-dependent). Defaults must never be
substituted for a read.

## 4. Format conversion 0x3A — `FUN_180a7500` fully resolved (Q4)

`FUN_180a7500(buf, size, fmt)` is the conversion dispatcher:

```c
uint FUN_180a7500(int buf, byte size, undefined1 fmt) {
  uVar1 = FUN_18163cf4(fmt);              // element size for fmt
  if (1 < uVar1) {
    if ((uVar1 < size) && (size == uVar1 * (size / uVar1)))
      for (i = 0; i < size/uVar1; i++) (*DAT_180a7794)(buf + uVar1*i, uVar1, fmt);
    else
      uVar1 = (*DAT_180a7794)(buf, size, fmt);
  }
  return uVar1;
}
```

`FUN_18163cf4` is a table lookup (confirmed in disassembly):
`return *(u32*)(0x3C12E3B0 + fmt*4)` — the element size comes from a
runtime RAM table of the engine and is not statically readable.

The key fact: the converter pointer **DAT_180a7794 is a ROM
constant** equal to `FUN_18163d0a`, and the whole body of
`FUN_18163d0a` is four bytes:

```
18163d0a  mov r6,r2
18163d0c  rts/n
```

The stub neither reads nor writes memory. The "conversion" step in
this firmware **never modifies data** — for any format, any size.

Applied to m100 (size=1, fmt=0x3A):

- if elem(0x3A) ≤ 1 — `FUN_180a7500` returns immediately, byte
  untouched;
- if elem(0x3A) > 1 — the divisibility condition fails (1 is not a
  multiple of elem, and not greater than elem), the else branch runs:
  one call of the empty stub on the 1-byte buffer — byte untouched.

The proof does not depend on the unreadable runtime value of
elem(0x3A): both branches are no-ops. After that,
`FUN_181592e4(0x14, local, 1)` stores the byte verbatim, and the mode
state machine reads FS 0x14 with the getter `FUN_1815927c` with no
conversion at all (`FUN_1810623c`).

**Verdict (Q4): the value 2 (cool) written at row[8] lands in field
0x14 as exactly 2.** The fmt-0x3A caveat is closed. The same no-op
holds for every format used by this table (0x00, 0x01, 0x02, 0x1E,
0x3A): the wire image of row 4605 is byte-identical to the field-store
image, so a serve image can be written back as-is.

## 5. Final verdict (Q5)

### 5.1 Constructing the row without a read — not safe

- A full 35-byte frame needs values for 34 bytes besides the mode
  byte. The current values are unknown (§3.1) and factory defaults
  do not replace them (§3.2). The thermostat would accept invented
  values without complaint: the store performs no value validation,
  the FS setter checks only offset ranges, and the one semantic
  guard — the coercer `FUN_18148492` — applies to field 0x14, not to
  the rest.
- A short frame (9 bytes) is no better: it **zeroes** 13 fields
  (§1.4), among them the 8-byte field 0x6B5, the 6-byte field 0x5D
  and the 0x6FC..0x703 group, all of unknown semantics. And even the
  frame-covered fields of rows 0..7 (0x1A, 0x1B — the changeover
  delay, 0x1E, 0x1F, 0x20, 0x21, 0x1C, 0x15) would have to be filled
  with something — those are live configuration fields, not padding.
- Bottom line: any blind write is not "set the mode", it is "rewrite
  the entire 4605 configuration object with unknown values". Not
  recommended.

### 5.2 Who writes 4605 in the stock system — nobody, over the bus

Full sweep of all project captures:

- All trace files: **101,352 frames** parsed — frames with reg=4605
  (any function, any source/destination): **zero**.
- An external boot capture from another system (36,141 bytes): no
  function+4605 pattern, and not a single raw `46 05` byte pair at
  all.
- The InfinitESP/Infinitive sources and the external research corpus:
  no mention of 4605.

The thermostat makes its own configuration changes not through the
table but directly in the field store, via the dictionary layer
(string setter `FUN_181ddd66`, seeder `FUN_181ddfc0`, coercer
`FUN_18148492` → `FUN_181592e4`). The bus write path for 4605 (DIR-A)
exists for an external bus master of the manufacturer's
service/commissioning-tool class (the same class that occupies the
diagnostic seat 0x93); no such write has ever been observed on this
bus. No ready-made sample of the 4605 row exists in the captures.

### 5.3 The remaining way to obtain the row — read it

Per §3.2, table 4605 is served through DIR-C: read it directly
(function 0x0B, dst 0x20, reg 4605). The earlier live refusal is not
statically explained; the read is the only source of current values,
and it also yields the ready row for RMW.

Once the read is obtained, the write construction is exact and safe:

```
payload = serve_image_4605 (35 bytes, as read)
payload[8] = mode code (0 auto / 1 heat / 2 cool / 3 off / 4 fan-only)
frame: func 0x0C, dst 0x20, reg 4605, full 35-byte payload
```

- All bytes copy 1:1 — there is no conversion (§4).
- payload[27] (the RAM byte of the serve image) is ignored on write
  (the DIR-A hole) — its value in the frame is irrelevant.
- No member of 4605 has a callback — the write has no side effects in
  code beyond the fields themselves; the mode state machine picks up
  field 0x14 on its next tick (`FUN_1810623c`, ~1 Hz).

### 5.4 What remains unproven (honestly)

- The runtime element-size value for fmt 0x3A (RAM table at
  0x3C12E3B0) was not read; it does not affect the §4 verdict (both
  branches are no-ops).
- The runtime field-store size was not read; the indirect lower bound
  is ≥ 0x1FE1 from member targets and dictionary keys.
- The semantics of the 4605 fields other than 0x14 (mode) and 0x1B
  (changeover delay) are not established; only dictionary
  ranges/defaults are given.
- The cause of the live `REG? 20 4605` silence in the test session
  was not found in the thermostat's code; the hypothesis that the
  reply was suppressed because of FS 0xFE4 did not hold (see the size
  bound above).
- The exact role of the service call `FUN_1823c6e4` (a memcpy variant)
  at the entry of `FUN_180a757a` is unclear from the decompilation;
  it does not affect the frame → staging → conversion → field-store
  data flow.

## Evidence base

- Decompilations (Ghidra headless): `FUN_180a4da6` (dispatcher),
  `FUN_180a8af8` (gatekeeper), `FUN_180a8454` (store), `FUN_180a757a`
  (member write), `FUN_180a7500` + `FUN_18163cf4` + disassembly of
  `FUN_18163d0a` (conversion), `FUN_180a7eb0` + `FUN_180a815c` +
  `FUN_180a44ee` (serve), `FUN_1815927c` / `FUN_181592e4` (FS
  getter/setter), `FUN_180a4d9e` (stub), `FUN_180a49a8` (job queue),
  `FUN_1823da24` (memset), `FUN_180a7688` (internal write path, for
  the `FUN_180a764a` contrast).
- Parse of the firmware image (base 0x18040000): DIR-A at
  0x182C1440 + array A at 0x182C1730; DIR-C at 0x182BBD58 + index at
  0x182BC528 + array B at 0x182BC5D8; function pools resolved from
  image values (PTR_DAT_180a8690→0x182C1440,
  PTR_DAT_180a8698→0x182C1730, PTR_FUN_180a7790→FUN_18163cf4,
  DAT_180a7794→FUN_18163d0a, DAT_18163d6c→0x3C12E3B0).
- Dictionary descriptors: the Clarinox descriptor table dump.
- Captures: all project trace files (101,352 frames, full JSON
  parse) and the external boot capture (byte search).
