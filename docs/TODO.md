# zar-multiplayer to-do

## Port to game v0.44.0: remaining work

Done:
* Addresses and mod version 22.0.
* The ping ring colour registers.
* The live test scripts pass in game v0.44.0 on one PC: start-up, hosting, joining, leaving, notices, a real Steam lobby.
* **Guests can no longer delete each other's placements.**
  * The bug: every guest shares the game's one guest seat, so each guest's game believed it owned every guest's placements. With three players, guest 2's Refund All removed guest 1's garrison and paid guest 2 the refund.
  * The fix (`own3.h`, used in `relay.h`, host side only): the relay remembers which guest sent each `+ p` line, rewrites every host Plan per guest (its own guest-seat lines stay `g`, other guests' become `p`), and drops a guest's removals of lines it does not own (logged as `PLAN3 OWN WARN`).
  * Seen on screen on 2026-11-24 with three players: guest 2's Refund All left guest 1's garrison and money alone, before a battle and after Retry; the battle's state checks all matched.
  * Choices to review:
    * The Start text still goes to every machine unchanged, so the per-guest view applies in planning only.
    * A `g` line the mod has never seen (Continue, a new level) counts as guest 1's.
    * The placements of a guest who leaves belong to nobody while other extra guests remain; no guest can remove them.
  * Not enforced: a modified client placing a gate on another guest's zone (the host game only knows "a guest's").

Battles: no script can start one, so two were played by hand on one PC on 2026-11-23 (Boston level 1, one turret, no abilities, lost within a minute).
* Two players: 49 host/guest state checks and 48 extra-pool checks matched, none mismatched.
* Three players: 50 + 50 state checks and 49 extra-pool checks matched, none mismatched. Guest 2 was merged into the battle, and Ready was gated on both guests.
* Pings showed in the host's, guest 1's and guest 2's colours on all three screens, in planning and in battle. This confirms the ping ring fix.
* Not exercised: any ability (so the pool swap never had to charge one to a player), guests placing units, money sharing, the Gunship, a long battle.

Open:
* The unit tests still replay a traffic capture from game v0.43.1. The host log of the two-player battle is not accepted as a capture (24 failures, the same as with no capture).
* A test-only command that starts a battle would make the battle checks repeatable.

The items below come from the game's v0.44.0 changelog ("Update #2") and a static comparison of the two game builds. None has been seen running.

Must support:

* **Co-op money sharing is switched off with three or more players (stop-gap, not yet seen on screen).**
  * The game's Refund All evens out the money when one of the two co-op players holds more than half (`gift` / `gtook` lines, the host's record of the guest's money as `gmoney`, a notice at stage start). The game knows one partner; every guest of the mod sits on its one guest seat.
  * Seen on screen with three players before the stop-gap:
    * one host gift of $10,352 went to both guests and both took it, so money was created; guest 2's `gtook` and `gift` reached the host game as guest 1's;
    * an extra guest's money was overwritten at battle start (guest 2 went from $1,556 to guest 1's $1,505; older than v0.44.0);
    * an extra guest with nothing placed was shown the "holds more than their share" notice about another guest's placements.
  * While an extra guest is joined (`plan3.h`, `relay.h`, `sharesw.h`):
    * a guest's edit loses its `money`, `gift`, `gmoney` and `gtook` lines (guest 1's too); the relay keeps each guest's money itself;
    * the host's Plan to every guest loses `gift`, `gtook` and `gmoney`, and the host's `money` becomes minus infinity, so no guest's game can hand money over and none shows the notice;
    * the Start text loses `gmoney`, so every guest keeps its own money across a battle;
    * the host game's "guest's money is known" byte is cleared once per frame (verified code window, see `retarget\`), so it hands nothing over, shows no notice, and writes no `gmoney`;
    * one exception: guest 1 may still acknowledge a host gift made before the third player joined, so the Start gate (gift taken) can open.
  * With two players, or after the last extra guest leaves, everything is the game's own again (checked byte for byte in the unit tests).
  * Remaining:
    * sharing across all players (what "even out" means with three or more; the half rule is the game's);
    * a co-op save made with three or more players probably has no guest money note (the game writes it only while it knows the guest's money; not checked), so a later two-player Continue may not give the guest its money back;
    * Continue with three players does not hand the guest its saved money either;
    * a host gift made in the same instant the third player joins can be lost (its `gift` line is removed before the guest takes it).
To check in a live session:

* **The reworked Gunship.**
  * It circles a spot, leaves after a minute, returns 30 seconds later, and can be clicked for status and kills.
  * A static reading found no per-seat state for it outside the pool blocks the mod swaps: each Gunship is its own entity in a global list (phase, return countdown, kills), its charges come from the swapped stock block, and the executor's new per-kind end-time call only reads the ability kind and configuration values. No change to the mod is expected.
  * To confirm with three players: two players' Gunships active at once, each debiting its own pool, both returning on every PC with the state hashes still matching.
* **Early-battle lockouts with three or more players.** The 15-second lockouts (Call to Arms, Detonate, the air strikes) use the battle clock and, on a guest, data mirrored from the host's session. Check that an extra guest's game holds that data: an ability accepted on one PC and refused on another in the first seconds of a battle would be the symptom.
* **Ownership view (Shift+V)** colours buildings by owning player. Every guest shares the game's single guest seat, so all guests show as one colour. Per-player colours would be a new feature.
* **Continuing a co-op save** now returns the guest's own placements and money. What happens to an extra guest's placements on Continue is unknown.
* **Battle start with a balance in debt.** The game cannot see extra guests' money, so an extra guest in debt is not caught (see the loadout cost item below).
* **Charges and costs changed** (cruise missile charges, tank reload, Call to Arms cost, the 15-second lockouts). Confirm that extra guests' pools are built by the game's own routine and that the mod holds no charge count of its own.
* **Fonts up to 200%, wrapped message boxes, two new languages.** The mod's notices and roster line go through the game's text system; check that the roster line still fits at the largest font.
* **The game keeps crash logs for the next launch.** Several live tests read the game's own co-op log; the scripts may need adjusting.

Known limits:

* **Mac.**
  * The game now runs on macOS; the mod is Windows-only, and a mod session cannot be joined without the mod.
  * As of 2026-11-23 Mac is not supported (stated in the README); ways to support it are still being looked into.
  * The cheap route to try first: the Windows game and mod under a Windows compatibility layer on the Mac, with the layer told to load the game folder's `dbghelp.dll`. A native macOS mod would be a second project.
* **Custom maps.** A map request (Map_Want) from an extra guest appears to be dropped by the relay, so an extra guest who lacks the host's custom map probably cannot fetch it. Not tested; not new in v0.44.0.

## Packaging

- The player zip does not include `LICENSE` (MIT, added after 21.1 was released). Have `package\make-package.ps1` copy it into `mods\zar-multiplayer\` from the next version on.

## Open after 21.1 (2026-11-22)

21.1 fixed:
* Mod-log privacy: per-run address tokens, and no paths, lobby id or nonce.
* Development switches are only in `-Dev` builds.
* The control channel's send queue.
* Relay input checks.
* Validation of extra guests' loadout and money.
* Stale docs.

Still open:

* **No time-out for a guest who stops sealing turns.**
  * The battle is lockstep, so one connected but silent guest stalls everyone. The host only logs `STALL ... minimum seal is from Gn` (`relay_tick`, `relay.h`).
  * Fix: in `relay_tick`, track when each guest's seal last advanced (`R->gA[g]`). If one guest alone holds the merged seal (`r_min_gate`) past a limit, drop that guest and notify the others:
    * extra guests go through `R->reject[g]` -> `x_close_locked`;
    * guest 1's link is the game's own socket, so dropping it is the game's call.
  * Undecided: the limit (alt-tabbing for a minute is legal) and what the other players see.
* **Steam mode has no way to refuse or remove a lobby member.**
  * `sn_is_member` in `steamnet.h` is the only gate, and Steam has no client-side lobby kick.
  * Fix: a block list in the tunnel core (refuse the hello, close the session) and a roster action in the panel.
* **Steam items that need the two-account test** (`docs\steam-mode.md` section 6):
  1. The session-failed offsets (A5; only one log line is affected).
  2. Session requests from non-members are passed to the game and watched for 8 s (A8 / A10).
  3. What an unmodified host sees of the "look-in" join (A2).
* **`live-test-fallbacks.ps1` asserts the game log ("told the player") only for the host** (sections m / o / p). Guest logs are saved by `Save-GameLogs` but never checked. Fix: add the same `Told` checks for guests B / C.
* **An extra guest's loadout is range-checked, not cost-checked.**
  * The game doesn't enforce this for guest 1 either (`docs\history\stage06-planning.md` A.4). 21.1 refuses levels outside 0..1000 (`P3_LV_MAX`, `plan3.h`) and money that isn't a finite non-negative float.
  * The exact rule is: the sum of level × `sp_cost` must stay within the stage's SP, and each item's level within its `max`.
  * Enforcing it needs, none of which is read today:
    * the stage's SP total, from game memory (the address is not in the inventory);
    * each item's `sp_cost` / `max` from the moddable config;
    * a confirmed encoding of `money`.
* **Guests trust the host's LOADOUT frame.**
  * `p3lo_parse` accepts any levels, and `p3_stock_from_levels` multiplies them unchecked.
  * A 21.1 host sends validated values; a hostile host is not covered.
  * The guest parser was left alone so 21.0 hosts still work.

## Behaviours with no live test

The old stage 14-23 scripts were folded into `live-test-direct.ps1`, `live-test-fallbacks.ps1` and the `*24` scripts. The offline tests in `src\test` cover the logic of the following, but nothing tests them live:

* **Panel interaction via posted window messages:**
  * the launcher button and the host / join forms;
  * SHOW / COPY / PASTE and the clipboard;
  * panel error messages and role swap;
  * a 60 s resize / toggle soak.

  Only the offscreen render (`build-ovl-harness.ps1`) and `tests_s19.inc` remain.
* **Longer and larger sessions:**
  * a 5-instance, 120 s soak;
  * notice order with host + 4 guests (`live-test-fallbacks.ps1` m uses only 2);
  * artificial latency (`ZAR_LAT_DEBUG_DELAY`);
  * own-join notices for guests 3 and 4.
* **Real old binaries.** None are kept. `live-test-direct.ps1` g fakes old peers with raw sockets (preamble `ZCOP`, protocol 19).
* **Non-loopback hosting.** `live-test-direct.ps1` without `-LoopbackOnly` triggers a firewall prompt; in loopback mode, 3 checks are skipped.

## Retarget tool

`retarget\` was built in stage 22. Usage and the retarget procedure are in `retarget\README.md`.
* It has a 151-entry inventory, most entries with 2-3 independent recipes, and generates `gameaddr.generated.h`.
* It passes self-tests on the current exe, plus synthetic-PE and mutation tests (`retarget\run-all-tests.ps1`).

First real update (game v0.43.1 -> v0.44.0, Steam build 26799228, for mod 22.0):
* The v0.43.1 inventory against the new exe gave 6 same, 131 moved, 6 ambiguous, 5 not found, 1 disagreement and 2 changed constants (co-op protocol 9 -> 11, co-op block size 0xA30 -> 0xA50).
* 25 entries were found by one recipe only, 10 code windows were flagged for review, and 12 entries were unresolved in all.
* The weak spots were the predicted ones: mid-function hook points and call-return sites (cursor / ping blocks, the sim tick), and recipes tied to register numbers, stack offsets, a too-short pattern or one string literal.
* Every flagged item was settled by hand against the decompiled code. The ten windows are the same routines, re-compiled; the executor window also gained a call, and the free_all call window became 3 bytes shorter.
* The wire protocol, the pool / swap machinery and the kind tables did not change. Only the Plan / Plan_Edit / Start text gained lines (not handled yet).
* The seeds were re-based on the new exe and `inventory.ini` re-derived with 0 warnings; the scan of v0.44.0 gives 151 same.
* Scanning the old v0.43.1 exe with the new inventory gives 7 same, 138 moved, 3 ambiguous, 1 disagreement, 2 changed. Window recipes are per build.
* Fixed: the enum comparison over-reported `Deploy_Kind` as four added members when only `AC130 = 4` was new. It split the reference list in place, which cut it short.

Limits met:
* A window entry cannot take explicit recipes (`derive.inc` skips the window set-up when `r1=` is given).
* A window whose length changes between builds cannot be written for two builds.

Open:
1. Some facts can't be checked by pattern: wire layouts beyond the enums, the Deploy payload, queue field order.
2. Later, maybe: let the mod find its locations by pattern at start-up. This is riskier, because a pattern can match code whose meaning changed.

Keep a copy of the current exe (`game-copy\`, v0.44.0) to check patterns against.

## History

Design notes per stage are in `docs\history\`.

* **21.0 (stage 24, 2026-11-19): Steam mode.**
  * Host with a Steam lobby and tunnel over ISteamNetworkingMessages; guests join by invite.
  * Tested on one PC only; see `docs\steam-mode.md`.
  * Direct mode is wire-compatible with 20, and the loader is unchanged.
* **20 (stage 23, 2026-11-18): renamed from zar-coop to zar-multiplayer.**
  * Wire tag `ZMPL`, protocol 20; incompatible with 19.
  * Steam observe logging in `role = menu` (`steamlog`).
  * One player zip; the helper `.cmd` files were removed.
* **19 (stage 21, 2026-11-18): one port.**
  * The host forwards a single port (default 27015), and every guest, including the first, is password-checked there. This closed the old hole where the game's own port took the first guest without a password.
  * The game's listener is local-only.
