# Version 15.0: green box untouched, blue roster summary, per-player ping in the in-game line

Tags: [disasm] read in the exe's disassembly (stage 15/16 evidence), [unit] offline test (src\test\tests_s17.inc, harness_msg.inc), [live] loop-back run (logs\live).

## What the game does (facts used)
* The in-game status text is `tr_format(out, key "coop.status.connected", args)`, args = 2 named pairs {name, ms} built by the caller at 0x450312..0x450554 [disasm: evidence of stage 16
  `dis-battle-status-call-0x450312.txt`]. `ms` = `(int) (float[RVA 0x6C7E4C] * float[RVA 0x60BF70])` formatted by the game itself (the 0x6C7E4C float is the smoothed round trip of the
  Pong samples, protocol.md); so the number the game prints is the round trip to its ONE partner (guest 1 on the host, the host on a guest). The template (lang) is
  `CO-OP  with {name}  {ms} ms` - the game's own words, two spaces before the number, "with" cannot be dropped without changing the language file (not done).
* The result string lands in the game's ring buffer (256 KiB, wraps); our replacement of the `{name}` VALUE is a static buffer of at most 63 bytes, so the buffer capacity is not a limit.
  Whether the drawn line is clipped at the screen edge is NOT known (the draw code after 0x44f8de was not analysed): the text between the game's words is limited to 56 characters
  (the whole line <= 76 characters). Needs the user's eyes.
* Glyphs: ASCII goes through sokol-debugtext, other characters through the game's own atlas (stage 15 notes) -> the new text is plain ASCII only; the separator is ", " (no middle dot).
* Pings: the game answers every Ping (kind 10) with a Pong (kind 11) echoing the 8 bytes; the host mod already sent a Ping to each extra guest twice a second (its stamp was GetTickCount64, now a
  microsecond monotonic stamp) and ignored the Pong. A guest's own Pings (guest 1 -> host game, guests 2+ -> host mod) are unchanged.

## Measurement
* Host: guest 1 = the game's own float x factor (read-only, SEH, range checked; the number its own status line prints). Guests 2+ = the mod's own Ping/Pong, `now - stamp`, smoothed
  `0.3 new + 0.7 old`, capped at 999, unknown after 6 s without a Pong. (Reason for not measuring guest 1 from the frames: the game's Ping stamps are in the game's own clock units.)
* Guest: own round trip = the game's `ms` argument as printed (parsed from the args at format time).
* Distribution: host -> every guest, ~1 Hz, only with 2+ guests, kind 0x3B `K_P3_LAT` on the control channel (0x37..0x3A were taken by the cursor frames; the unit test caught a first
  choice of 0x37): `[0x3B][ver 1][count][count x (idx 1..7, u16 LE ms)]`, <= 24 bytes. Receiver checks version, length, index range, duplicates, value <= 9999, otherwise "malformed control
  frame" (like every private kind). A v14 guest's parser ignores unknown kinds (`return 1`) [unit: oldpeer-v14-result.txt, compiled against the stage 16 session.h]. The host never receives
  anything new from guests.
* Display: host = each guest's round trip to the host; guest = `own + that guest's` for another guest (traffic between guests passes through the host), the host entry (the game's partner,
  always last) is the game's own number.

## Line builder (notice.h `ntc_line_build`)
`<others in index order, "Name 38 ms">, ..., <partner name>` + the game's `  <ms> ms`. Missing value -> name only. Stale table (6 s) -> names only. Levels: names to 20, to 8, then
"Guest n" -> "Gn" and others to 4 letters, then entries from the highest index are dropped into "+K" before the partner. 56 characters maximum. Fewer than 3 players or the game's partner not
in the roster -> the game's own text.

## Roster summary on the menu line (`ntc_summary`, msghook.h)
After a roster change and after the last notice was shown (`NTC_SUM_DELAY_MS` = 6 s), on a menu-type screen, with nothing queued, the persistent line {RVA 0x6B7650 ptr, 0x6B7658 len} is
set through the game's `coop_say` to `CO-OP: N players - <host> (host), Guest 1, ... +K` (<= 64 chars) - only if the line still holds the mod's own last text (byte compare) or is empty; if
the game wrote something there, the summary waits and nothing is overwritten. After a notice replaced it, the summary is due again. Not written in HUD modes; nothing is written once
fewer than 3 players remain.

## Not done / limits
* `coop.status.stalled` ("waiting for {name}...") and the other variants are unchanged (their key headers were not located; the host's stall can be caused by any guest, which the game's text
  does not know).
* The in-game text itself (planning / battle) was never drawn in these tests.
