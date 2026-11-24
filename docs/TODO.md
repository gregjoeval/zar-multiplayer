# zar-multiplayer to-do

## Port to game v0.44.0: remaining work

Done: the addresses and mod version 22.0, and the ping ring colour registers. The live test scripts pass in game v0.44.0 on one PC (start-up, hosting, joining, leaving, notices, a real Steam lobby). No script can start a battle, so two were played by hand
on one PC on 2026-11-23 (Boston level 1, lost within a minute, one turret, no abilities): with two players 49 host/guest state checks and 48 extra-pool checks matched and none mismatched; with three players 50 + 50 state checks and 49 extra-pool checks
matched and none mismatched, guest 2 was merged into the battle, Ready was gated on both guests, and pings showed in the host's, guest 1's and guest 2's colours on all three screens in planning and in battle, which confirms the ping ring fix. Not exercised:
any ability (so the pool swap never had to charge one to a player), guests placing units, money sharing, the Gunship, a long battle. The unit tests still replay a traffic capture from game v0.43.1: the host log of the two-player battle is not accepted
by the tests as a capture (24 failures, the same as with no capture), which needs looking into. A test-only command that starts a battle would make all of this repeatable. The items below come from the game's v0.44.0 changelog ("Update #2") and from a static comparison of the two game builds; none has been seen running.

Must support:

* **Co-op money sharing.** The game's Refund All now evens out the money when one of the two co-op players holds more than half, and a notice at stage start says when one player holds more. On the wire this is the new `gift` / `gtook` lines in the
  planning text and `gmoney` in the host's plan. The game knows two players; the mod keeps extra guests' money to itself (`relay.h`, `plan3.h`). To do: decide what "even out" means with three or more players; strip `gift` / `gtook` / `gmoney` from an extra
  guest's Plan_Edit so they cannot be taken for guest 1's; drop the "host Plan never carries gmoney" warning; find out what an extra guest's game does with the host's lines (needs a live test).

To check in a live session:

* **The reworked Gunship.** It circles a spot, leaves after a minute and returns 30 seconds later, and can be clicked for status and kills. A static reading of game v0.44.0 found no per-seat state for it outside the pool blocks the mod swaps: each Gunship is
  its own entity in a global list that carries its phase, return countdown and kills; its charges come from the swapped stock block; and the per-kind end-time call that the battle executor gained only reads the ability kind and configuration values. So no
  change to the mod is expected. To confirm with three players: two players' Gunships active at once, each debiting its own pool, and both returning on every PC with the state hashes still matching.
* **Early-battle lockouts with three or more players.** The 15-second lockouts (Call to Arms, Detonate, the air strikes) are computed from the battle clock and, on a guest, from data mirrored from the host's session. Check that an extra guest's game holds that
  data too: an ability accepted on one PC and refused on another in the first seconds of a battle would be the symptom.
* **Ownership view (Shift+V)** colours buildings by owning player. Every guest shares the game's single guest seat, so all guests show as one colour. Per-player colours would be a new feature.
* **Continuing a co-op save** now returns the guest's own placements and money. What happens to an extra guest's placements on Continue is unknown.
* **Battle start with a balance in debt.** The game cannot see extra guests' money, so an extra guest in debt is not caught (see the loadout cost item below).
* **Charges and costs changed** (cruise missile charges, tank reload, Call to Arms cost, the 15-second lockouts). Confirm that extra guests' pools are built by the game's own routine and that the mod holds no charge count of its own.
* **Fonts up to 200%, wrapped message boxes, two new languages.** The mod's notices and roster line go through the game's text system; check that the roster line still fits at the largest font.
* **The game keeps crash logs for the next launch.** Several live tests read the game's own co-op log; the scripts may need adjusting.

Known limits:

* **Mac.** The game now runs on macOS; the mod is Windows-only, and a mod session cannot be joined without the mod. As of 2026-11-23 Mac is not supported (stated in the README), and ways to support it are still being looked into. The cheap route to try first is the Windows game and mod
  under a Windows compatibility layer on the Mac, with the layer told to load the game folder's `dbghelp.dll`; a native macOS mod would be a second project (loading, hooking, every game address and the panel are Windows-specific).
* **Custom maps.** A map request (Map_Want) from an extra guest appears to be dropped by the relay, so an extra guest who lacks the host's custom map probably cannot fetch it. Not tested; not new in v0.44.0.

## Packaging

- The player zip does not contain the project's `LICENSE` file yet (MIT, added after 21.1 was released). Have `package\make-package.ps1` copy it into `mods\zar-multiplayer\` from the next version on.

## Open items after the 21.1 review fixes (2026-11-22)

What 21.1 fixed: privacy of the mod log (peer addresses are per-run tokens, no full paths, no lobby id, no nonce), development switches only in the `-Dev` build, the control channel's send queue (no sleeping under the relay lock), input checks in the relay
(zero-length frames, extra guests' command ticks, out-of-memory line), validation of an extra guest's loadout and money values, stale comments and docs. What it did NOT fix:

* **No time-out removes a guest who stops confirming turns.** The battle is lockstep: every live guest must seal each tick, so a guest that stays connected but stops sending Seal frames (frozen game, hostile client) makes the whole battle wait
  (the host only logs `STALL ... minimum seal is from Gn`, `relay_tick` in `relay.h`). A fix would go in `relay_tick`: remember when each live guest's seal last advanced (`R->gA[g]`), and when one guest is the only thing the merged seal waits for
  (`r_min_gate`) for longer than a limit, drop that guest through the existing paths (`R->reject[g]` -> `x_close_locked` for extra guests; for guest 1, whose link is the host game's own socket, closing it is a decision for the game's own handling)
  and tell the others (notice). What is missing is the decision how long the limit is (a player alt-tabbing for a minute is legal) and what the other players should see.
* **A host cannot refuse or remove a lobby member in Steam mode.** Everybody who is in the lobby and sends the tunnel hello is served like a direct guest (`steamnet.h`, `sn_is_member` is the only gate); there is no per-member ban list and no panel
  button, and Steam has no client-side kick for lobbies. A fix needs a block list in the tunnel core (ignore / close the session of a member, refuse its hello) plus a roster action in the panel.
* **Steam items still unverified, they need the two-account test in `docs\steam-mode.md` section 6:** (1) the session-failed struct offsets (state @176, end reason @180 of `SteamNetConnectionInfo_t`) are "recalled, not verified" (assumption A5); wrong
  numbers only spoil one log line; (2) a session request from a user who is NOT (yet) a lobby member is passed on to the game unchanged and watched for 8 s (`steamnet.h`, "session request from ..., not in the lobby (yet)": the game's own accept logic
  then decides, assumption A8/A10); (3) the short "look-in" join the mod makes when Steam gives no answer to `RequestLobbyData` and what an UNMODIFIED host sees of it (assumption A2, section 2.2): a lobby member that joins and leaves quickly.
* **`live-test-fallbacks.ps1` checks the game's own log ("told the player") only for the HOST's game** (sections m / o / p). The guests' game logs are copied by `Save-GameLogs` but never asserted, so a regression in what a guest's game says
  (the guest-side notice order, the guest's own join notice) would not be seen. A fix: the same `Told` checks for the guest instances B / C with their expected sequences.
* **An extra guest's loadout is only range-checked, not checked against its cost.** The game itself enforces nothing for guest 1 either (the host takes the levels and the money as sent, see `docs\history\stage06-planning.md` A.4); the loadout screen of the
  guest's own game limits the player to its skill points (SP): sum of level x `sp_cost` per item <= the stage's SP, and an item's `max` (all 0 = no cap in the shipped config.ini). 21.1 refuses levels outside 0..1000 (`P3_LV_MAX`, `plan3.h`) and money that is not
  a finite non-negative float. To enforce the exact rule the host mod would have to know (a) the stage's SP total (`[skill_points]` formula over the stage's civilian count, `bonus_percent` and mutators; read from the running game's memory, address not in the
  inventory), (b) every item's `sp_cost` and `max` from the (hot-reloadable, moddable) config, (c) the encoding of the `money` line for sure (captured values are float bit patterns; only positive ones were ever seen). None of these is read today.
* **A guest trusts the host's LOADOUT frame** (`p3lo_parse` accepts any levels): validation is done on the host only, so every machine gets validated values from a 21.1 host; a hostile host is not covered (and `p3_stock_from_levels` multiplies unchecked, undefined
  behaviour for absurd levels). Changing the guest parser would refuse frames a 21.0 host may send, so it was left alone for wire compatibility.
## Live test scenarios that have no live test (state after the `src\old-tests` clean-up, 2026-11-21)

The old test scripts of stages 14-23 were removed: superseded copies (`live-lib18..23`, `smoke-test22/23`, `live-test23`) are covered by the `24` scripts, `live-test21` became `src\live-test-direct.ps1`, and the
scenarios of `live-test.ps1` (f), `live-test16/17` and `live-test19` (g, h) became `src\live-test-fallbacks.ps1` (version-differs message box, panel fall-backs, in-game notices against the real game, messages = 0,
wrong-password notice). The originals are in the project's stage archive (and will be in git history once the repository has one). These behaviours still have NO live test (the offline tests in `src\test` cover their logic):

* In-game panel driven by posted window messages (old `live-test19` a..f, `live-test20`): launcher button at the top left, host form / hosting view widgets, SHOW / COPY password / COPY address / COPY INVITE TEXT
  and the clipboard, join form typing and PASTE of the invite text, wrong-password / unreachable messages in the panel, role swap through the panel, 60 s of window resizing + panel toggling (handle / memory growth),
  panel pictures. Only the panel's offscreen rendering (`test\build-ovl-harness.ps1`) and its logic (`tests_s19.inc`) remain.
* Soak with 5 instances for 120 s and host + 4 guests notice order (old `live-test16/17` m): `live-test-direct.ps1` c runs host + 4 guests (slots, roster, latency table, leave / rejoin) but not for minutes, and
  `live-test-fallbacks.ps1` m checks notices with host + 2 guests only. Also dropped: artificial latency delays (`ZAR_LAT_DEBUG_DELAY`, the table is only checked for presence), the per-guest own-join notices of guests 3 and 4.
* Anything against an OLD BINARY: a v14 guest on a newer host (old `live-test17` w), a v18 guest / host against a v19 host / guest (old `live-test21` g). No old binaries are kept; `live-test-direct.ps1` g uses raw
  sockets for the old preamble (`ZCOP`, protocol 19), another protocol number and a stand-in non-mod host, which tests the host's and guest's reaction but not a real old game.
* Stage 14 / 16 window-title texts through a start-time host + 2 guests, host gone (`[HOST] hosting: 3 players (...)`, `[GUEST] left / host gone`), `Turn mod OFF.cmd` / `ON.cmd` (those files no longer exist) and the three-port
  design checks (data port P+1, control port P+2): retired. `live-test-direct.ps1` h / j and `live-test24.ps1` E check the title of a start-time host / guest, a wrong key, a missing host and the DISABLED flag.
* `live-test-direct.ps1` run WITHOUT `-LoopbackOnly` (hosting with `lan` = a 0.0.0.0 listener) asks Windows Firewall about the throwaway copy; the three 0.0.0.0-listener checks are skipped in loop-back mode.


## DONE in version 21 (stage 24, 2026-11-19): STEAM MODE (host with Steam / join through a Steam invite) - built, NOT yet tested between two real PCs

- A tunnel under the unchanged direct-link design: the host's mod runs the normal host session with its listener on 127.0.0.1 only, creates a Steam lobby (friends-only, 8 members, lobby data zmpl = 21)
  and opens the Steam invite dialog; every lobby member's connections are carried over ISteamNetworkingMessages channel 21 (reliable, framed, flow-controlled) to local connections to the host's own
  front door (from 127.77.0.x per member). A guest accepting a Steam invite (or +connect_lobby) is held while the lobby's data is read; a mod lobby is joined and the ordinary join runs against a local
  listener on 127.0.0.1; any other lobby is handed to the game unchanged. Details, risks and the two-person test script: stage24\analysis\steam-mode.md.
- Panel: HOST WITH STEAM next to HOST A GAME / JOIN A GAME; host view "Steam: lobby open, N players" + INVITE FRIENDS + roster; guest view connecting / connected / reason. Settings steam (default 1),
  steam_lobby (friends | invite). Direct mode untouched and wire-compatible with version 20 (DOOR_PROTO still 20); the loader is byte-identical to version 20.
- New game address (inventory entry G_PENDING_LOBBY, 0x6C8308) for +connect_lobby; the Steam import wrappers are now installed for steamlog OR steam and consume only the mod's own callbacks.
- Tests: offline harness with a fake Steam (host + 1 / 2 / 7 guests byte-exact, loss, fuzz, non-mod invites), wrapper integration test (steamobs-harness H10), live on real Steam (lobby create / data /
  callback consumption / teardown / second start), live with real game windows against a fake Steam hub (host + 2 guests through the tunnel).
- NOT verified (needs two Steam accounts): everything between two real PCs; see the ranked list in the analysis. First step for the next stage: run the two-person script and send both logs
  (zar-multiplayer-<pid>.log, lines starting with STEAMNET).
## DONE in version 20 (stage 23, 2026-11-18): Steam log in the normal mode, one clean package, renamed to "multiplayer"

- Steam logging inside role = menu: new setting steamlog (env ZAR_STEAMLOG), default 1 with role = menu, 0 otherwise; the 19-slot observer is installed at start-up exactly as in
  steam-observe and writes zar-steam-observe-<pid>.log next to the mod log. steamlog = 0 gives the old menu behaviour. The observer's slots are disjoint from the leaderboard guard
  and the GetCommandLine slots (proved in test\steamobs-harness.c H9, both install orders). Log rotation: 12 files / 40 MB per log family.
- One zip only: zar-multiplayer-v20.zip (dbghelp.dll, zar-multiplayer-READ-ME-FIRST.txt, mods\zar-multiplayer\...). Removed Setup.cmd, Host a session.cmd, Stop hosting.cmd, Turn mod ON/OFF.cmd,
  HOST-CHECKLIST.txt, the guest note and the spare loader copy. Remove.cmd now also recognises the v19 loader. Docs rewritten (README, WHAT-IT-DOES, READ-ME-FIRST, zar.ini.example).
- The mod was renamed from zar-coop to zar-multiplayer (folder, DLL, logs, panel "MULTIPLAYER MOD", notices "MULTIPLAYER: ..."); the wire tag ZCOP became ZMPL and the protocol number 20,
  so version 20 does NOT work with version 19 (an old peer is closed and logged as "OLD mod preamble"). The game's own --coop-* arguments, UI texts and messages are unchanged.
- Not tested: a real network, other PCs, a battle on this build; the roster summary line now fits one player name less (longer prefix, same 56-character cap).
## DONE in version 19 (stage21, 2026-11-18): collapse to one port

Built and tested on one PC: a host listens on one public port (default 27015),
every guest including the first is password-checked there, and the game's own
listener is local-only. This also closes the "password is not checked on the
game's own port" item further down. Still untested: a real network, other PCs,
a battle on this build. Original entry kept below for reference.

## (original entry) collapse to one port (agreed 2026-11-18)

**Goal.** A host forwards ONE TCP port instead of three (27015 game, 27016 extra
guests, 27017 handshake), and every guest, including the first, is password-checked.

**Design.** All guests connect to a single mod port. The mod checks the password
there, then relays the first guest's traffic to the game's own listener on the
same PC and carries its handshake/roster/latency/cursor frames on the same
connection. The game's own port is then bound to this PC only.

**Accepted consequences.** Everyone in a session needs the new version (it will
not mix with version 17 or earlier). A host + one guest session passes through
the mod instead of being the game's untouched two-player connection.

**Also do.** Update the panel's port hint to the single port; update README;
this closes the "password is not checked on the game's own port" item below.

## Password is not checked on the game's own port (not started)

**Problem.** When a host allows other PCs, the mod checks the password on its own
two ports, but the first guest connects straight to the game's own port (27015),
which the game opens to every address and which has no password. Anyone who can
reach that port and has the same game version can take the first-guest seat
without the password. Found in stage 18; behaviour is the same in every version
so far.

**Fix idea.** On the host, have the mod accept a connection on the game's port
only from an address that has already passed the password handshake on the
control port (and only within a short window), and close anything else before the
game sees it. Alternative: route the first guest through the mod's own port too.

**Until fixed.** Only host for other PCs over a home network or a private
virtual-LAN tool; do not forward port 27015 to the open internet.

## Retarget tool (BUILT in stage 22; first real update, v0.43.1 -> v0.44.0, done for mod 22.0)

**First real update (game v0.43.1 -> v0.44.0, Steam build 26799228; mod 22.0).** What the tool found when the
v0.43.1 inventory was run against the new exe (151 entries): 6 FOUND-SAME, 131 FOUND-MOVED, 6 AMBIGUOUS, 5 NOT-FOUND,
1 DISAGREE and 2 CHANGED constants (co-op protocol 9 -> 11, co-op block size 0xA30 -> 0xA50); 25 entries were found by
one recipe only and 10 windows were flagged for review; 12 entries were unresolved in all. The weak spots were the
predicted ones: mid-function hook points and call-return sites (cursor / ping blocks, the sim tick) and recipes that
were tied to register numbers, stack offsets, a too-short pattern or one string literal. Every flagged item was settled
by hand against the decompiled code (the ten windows are the same routines, re-compiled: displacements, registers,
struct offsets; the executor window also gained a call and the free_all call window became 3 bytes shorter). The wire protocol, the pool / swap machinery and the kind tables did not change;
only the Plan / Plan_Edit / Start text gained lines (not handled yet). The tool over-reported one thing: the
`Deploy_Kind` enum was reported as four added members, but only `AC130 = 4` is new (the old inventory already listed the
other three). Fixed: the comparison split the reference list with `strtok_s`, which cut that list short, so every member after the first looked new; it now parses both lists without changing them and reports added / removed / renamed / value-changed members. The seeds were then re-based on the new exe (reference RVAs of
`seeds.txt` replaced, the cross-build recipes of the weak entries written out, geometry of three windows changed);
`inventory.ini` was re-derived (0 warnings) and the scan of v0.44.0 gives 151 FOUND-SAME. Scanning the old v0.43.1 exe
with the new inventory gives 7 SAME, 138 MOVED, 3 AMBIGUOUS, 1 DISAGREE, 2 CHANGED (window recipes are per build).
Limits met: a window entry cannot take explicit recipes (`derive.inc` skips the window set-up when `r1=` is given), and a
window whose length changes between builds (the free_all call window) cannot be written for two builds.

**Status (stage 22).** Done: `retarget/` (built in stage 22) - `retarget.exe` (static, ~0.5 s per scan; usage and the
step-by-step retarget procedure in `README.md`), the inventory (`inventory.ini`, 150 entries: functions, mid-function
hook points, call-return sites, globals, tables, import slots, 28 verified code windows, constants, a swap-footprint
check; 121 entries have two or three independent locator recipes), generated build input (`gameaddr.generated.h`) and
`report.md`/`report.txt`/`results.csv`. Semantic checks: 13 `.odinti` enums member by member, protocol version 9,
queue/batch entry size, co-op block size 0xA30, pool-block footprint of the swap routine. The mod sources in
`stage22/src` take their addresses/windows/sizes from the generated header (the rebuilt DLL pair is byte-identical to the
stage-21 build). Self-test on the current exe: 150/150 FOUND-SAME, all multi-recipe entries agree. Tested without a second
real build: synthetic PE files (moved / ambiguous / not found / single-recipe / changed constant) and mutation tests on
copies of the exe. Run `retarget/run-all-tests.ps1` for all of it.
**Still open:** (1) the update above proved the tool on a real build (it needed hand work on mid-function hook points
inside the big inlined functions and on windows whose routine was re-compiled); the live behaviour of the mod on
v0.44.0 is not yet tested; (2) a few
facts cannot be checked by pattern at all (wire layouts beyond the enums, Deploy payload layout, queue field order);
(3) the mod still does not find its locations by itself at start-up (the "Later, maybe" below).

**Why.** The mod is built against one exact build of `zombies-arent-real.exe`
(SHA-256 `EFB71609...E3E3`, game v0.44.0). Any update that rebuilds the exe moves
the locations the mod depends on; the mod then goes inactive until it is rebuilt.
Today a rebuild means finding every location again by hand.

**Goal.** Given a new exe, produce a report of where everything the mod needs now
lives, so a small game update becomes a quick, mostly mechanical rebuild.

**What it should do**

1. Keep one inventory of every location the mod relies on, each with a search
   pattern taken from the current exe:
   - hooked functions and mid-function hook points (cursor/ping drawing, pool
     swap, battle start, bar rebuild, per-frame hook, message routines);
   - global state addresses (lockstep counters, command queue, ability pools,
     cursor and ping state, hold flags, partner name, config colour cells);
   - import-table slots (command line, leaderboard upload, Steam calls);
   - the byte windows the mod verifies before enabling each feature.
2. Scan a new exe and report each entry as: found at the same place, found moved
   (old and new address), found more than once, or not found.
3. Write the new addresses in the form the build uses, so found/moved entries
   need no hand editing.
4. Flag what pattern matching cannot prove: a changed co-op protocol version,
   changed message layouts, changed sizes of the ability pool or queue entries.

**Start from.** `stage1/scan.ps1` and `stage1/functions.csv` (pattern scanner for
79 named co-op functions), plus the addresses scattered through the mod sources
in the latest stage folder and the analysis notes in `stage2`, `stage5`, `stage6`,
`stage7`, `stage10`, `stage11`, `stage12`, `stage15`, `stage16`.

**Done when.** Run against the current exe it reports every entry "found at the
same place"; run against a deliberately shifted copy of the exe (test input) it
reports the moves correctly and a mod built from its output passes the offline
tests.

**Do it before the next game update**, while the current exe is still installed
to check the patterns against. Keep a copy of the current exe with the project
for that reason (`game-copy/` has one).

**Later, maybe.** Have the mod find its locations by pattern at start-up, so it
survives updates that only shift code. Riskier: a pattern can still match code
whose meaning changed, so the sync checks would be the only safety net.
