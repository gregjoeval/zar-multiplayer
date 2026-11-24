# zar-multiplayer to-do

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
* It has a 150-entry inventory, most entries with 2-3 independent recipes, and generates `gameaddr.generated.h`.
* It passes self-tests on the current exe, plus synthetic-PE and mutation tests (`retarget\run-all-tests.ps1`).

Open:
1. The first real game update is the only true test. Expect hand work on mid-function hook points and changed code windows.
2. Some facts can't be checked by pattern: wire layouts beyond the enums, the Deploy payload, queue field order.
3. Later, maybe: let the mod find its locations by pattern at start-up. This is riskier, because a pattern can match code whose meaning changed.

Keep a copy of the v0.43.1 exe (`game-copy\`) to check patterns against.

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
