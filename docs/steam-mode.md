# Steam mode (stage 24, mod 21.0; unchanged in 21.1 except that its development switches ZAR_STEAM_FAKE / ZAR_STEAM_NO_OVERLAY exist only in the -Dev build): design as built, untested assumptions, two-person test script

Status: **built and tested on one PC only** (offline harness with a fake Steam; real Steam for lobby creation / data / callback consumption / teardown; real game windows against a fake Steam hub).
**Nothing has run between two real PCs / two Steam accounts.** Everything in section 5 is a belief, not a fact. Steam IDs, names and addresses do not appear in this file or in any shipped file.

Earlier notes this builds on: `stage12\analysis\steam-transport.md` (the game's Steam path), `stage18\analysis\runtime-role.md` (host / join at run time), `stage21\analysis\one-port.md` (front door),
`stage19\analysis\overlay.md` (panel), real captures of a 2-player Steam session (guest observer log, host game log) were used for it; they are not included in this repository.

## 1. What was built

```
 HOST PC                                                          GUEST PC
 game (direct host, listener 127.0.0.1:eph)                       game (join 127.0.0.1:<tunnel listener>)
   ^  accept substitution (stage 21, unchanged)                      |  steer_connect: stays on the local listener (Steam guest)
 front door  127.0.0.1:<free port>  <-- per-member local TCP -->   tunnel listener 127.0.0.1:<free port> <-- ctl thread + game connect here
   (portmux.h + session.h: preamble, key, slots, per-source caps)     |
 tunnel core (steamnet.h)  ==== ISteamNetworkingMessages, channel 21, reliable ====  tunnel core
   Steam lobby (friends-only, 8, data zmpl=21)                       joins the lobby after reading its data
```

* **Direct design kept.** The game stays on its direct link, the relay / front door / session code is unchanged. The new layer only supplies the TCP connections: on the host it *connects*
  (from `127.77.0.<10+slot>`, one source address per lobby member so the front door's per-source hardening, portmux.h, treats each Steam guest separately), on the guest it *accepts* on a loopback listener.
* **Host (panel "HOST WITH STEAM", API `zar_host_steam`, debug `hoststeam`).** Picks a free port on 127.0.0.1, runs the normal host start with `lan = 0` (public listener on 127.0.0.1 only: **no public port**,
  the game's own listener stays on 127.0.0.1 too), creates a lobby on the main thread (`CreateLobby(1 = friends-only, 8)`; `steam_lobby = invite` makes it type 0 = private), sets lobby data `zmpl = 21`
  (read back), `SetLobbyJoinable(true)`, and opens the invite dialog (`ActivateGameOverlayInviteDialog`; skipped with a log line if `IsOverlayEnabled` is false). A random per-session key is generated for
  the front door and travels only inside the tunnel (WELCOME frame); it is never shown, never persisted, never logged.
* **Guest.** A `GameLobbyJoinRequested` callback (333) or the game's `+connect_lobby` argument (the game's global `0x6C8308`, inventory entry `G_PENDING_LOBBY`, taken by the mod's frame hook one instruction
  before the game reads it) is **held**. The mod asks Steam for the lobby's data (`RequestLobbyData`, callback 505), waits at most 2.5 s, then decides:
  `zmpl = 21` -> a mod lobby: the engine (controller thread) takes it (`ap_req_join`), the mod joins the lobby, sends HELLO to the lobby owner, receives WELCOME with the key, opens the local listener and runs the
  ordinary join (`zar_join` logic) against `127.0.0.1:<port>`. Another `zmpl` value -> a mod lobby of another version: not joined, **not** passed to the game, the panel says "different mod version".
  Data present and not a mod lobby -> the held callback is **given back to the game** (re-injected into the manual-dispatch queue, parameters byte for byte, original `user` field; `+connect_lobby`: the global is restored).
  **No answer / Steam answered "failed" (deviation from the brief, see 2.1):** the mod joins the lobby itself to read the data as a member; if it is not a mod lobby it leaves again at once and hands the invite to the game.
* **Tunnel.** One Steam message = one frame, channel 21 (the game polls channel 0 only), flags 9 (reliable + no-nagle; deliberately *not* AutoRestartBrokenSession: a broken session must end the tunnel),
  frames HELLO / WELCOME / OPEN / DATA / CLOSE (FIN or RESET) / CREDIT / PING / PONG (exact layouts in the header of `steamnet.h`), data chunks of at most 16 KiB (Steam's limit is 512 KiB; the largest message sent in
  any test was 16 393 bytes), per-stream sequence numbers that must match exactly, per-stream flow control (256 KiB window, credits of 16 KiB), several TCP streams per guest multiplexed over one Steam session.
  Back-pressure: a stream stops reading its local socket when its send queue holds a window; a Steam send that fails (`LimitExceeded` etc.) is retried next frame and counted; the sender is held back by credits.
  Liveness: ping every 4 s, a peer silent for 25 s or sends failing for 8 s is lost; Steam's own `SessionFailed` callback and `LobbyChatUpdate` (left / disconnected / kicked) end a peer at once.
  Peer lost on the host: its streams are closed, so the front door sees ordinary dropped connections and the existing handling runs. On the guest: all local sockets are closed, the control link drops, the
  existing "host gone" path reports it (state `failed(host-gone)`).
* **The game never sees the mod's Steam traffic.** The existing observer wrappers (`steamobs_win.h`, the exe's 19 import slots) are now *one* layer: `GetNextCallback` is wrapped by `sn_wrap_next` which calls the
  observer's logging wrapper (the same code as in version 20), then asks `sn_cb_filter` whether the callback is the mod's. Consumed: 504 / 505 / 506 / 512 of the mod's lobby (and, for a few seconds, of a lobby it just
  left), 703 for the mod's own `CreateLobby` / `JoinLobby` calls (the mod fetches the result itself with the *original* `GetAPICallResult`), 1251 session requests **of lobby members** (the mod calls
  `AcceptSessionWithUser` itself, only for members; a request from somebody not yet in the member list is passed on unchanged and watched for 8 s), 1252 session failures of tunnel peers, and 333 while it is held.
  Everything else is passed on unchanged and in order. A consumed callback is freed with the original `FreeLastCallback`; a re-injected one is not (the wrapper swallows the game's `FreeLastCallback` for it).
  `CloseSessionWithUser` by the *game* on a tunnel peer is blocked (the game's session-request handler could never have reason to; this is a guard). The mod's own Steam calls are made on the exports of
  `steam_api64.dll` directly, so the wrappers never see them.
* **Steam functions the game does not import** (`SetLobbyData`, `GetLobbyData`, `RequestLobbyData`, `SetLobbyJoinable`, the interface accessors, `IsOverlayEnabled`, identity helpers, `GetHSteamPipe`) are resolved by name from the
  loaded `steam_api64.dll`; the versioned accessors (`SteamAPI_SteamMatchmaking_v…`, `…Friends_v…`, `…User_v…`, `…NetworkingMessages_SteamAPI_v…`, `…Utils_v…`) are found by **scanning the export table** (preferred version = the one the
  game asks for: 009 / 018 / 023 / 002 / 011; else the highest). Verification before use: every export present, every interface non-null, Steam pipe non-zero, own Steam ID has the individual-account form, wrappers installed.
  Anything missing -> only the Steam mode is disabled ("STEAMNET: Steam mode DISABLED ..." in the log, reason in the panel), direct mode is untouched.
* **Threads.** All Steam calls run on the game's main thread (frame hook `mt_pump` -> `sn_main_tick`, and the wrappers inside the game's own callback loop). One worker thread serves the tunnel's sockets
  (`Sleep(1)` with `timeBeginPeriod(1)` for the life of the session). One lock protects the core; nothing in it calls back into the core while holding it. The controller thread only reads state and queues requests.
* **Panel.** Home: HOST WITH STEAM (disabled with the reason when Steam mode is unavailable) next to HOST A GAME / JOIN A GAME. Host view: "Steam: lobby open, N players", INVITE FRIENDS (reopens the dialog; disabled
  with an explanation if the overlay is off), roster, STOP HOSTING; no password, no port. Guest views: "Joining through Steam" + Steam status line + CANCEL, then "CONNECTED THROUGH STEAM N players" + roster + LEAVE;
  failures in plain words (`steam-unavailable`, `steam-lobby`, `steam-join`, `host-version`, `full`, `host-gone`).
* **Settings** (zar.ini / environment): `steam = 1` (ZAR_STEAM), `steam_lobby = friends | invite` (ZAR_STEAM_LOBBY). Test-only environment switches (never from the ini): `ZAR_STEAM_NO_OVERLAY=1` (skip the invite-dialog call itself),
  `ZAR_STEAM_FAKE=<port>:<node>` (fake Steam hub for live tests with several windows on one PC; the code is in the DLL but inert without the variable), debug-pipe commands `hoststeam`, `steaminvite`, `steamstate`.
* **Logging.** Every line starts with `STEAMNET`, in `zar-multiplayer-<pid>.log` (kept by the log policy). Steam IDs only as per-run tokens `user#N` / `lobby#N` (own = `(self)`, lobby owner = `(lobby-owner)`) in the observer's
  scheme; no names; never the key. Lines: lobby created / member joined / left, session request accepted / late / never, hello, welcome, stream open / closed (bytes, lifetime) per stream, send results other than
  success (first 8 per result code, then counted in the stats line), session failures with Steam's state and end-reason numbers, a stats line every 10 s while anything moves (msgs/s, bytes/s, peers, streams, worst
  round trip, send failures, drops, protocol errors), invite decisions.
* **Compatibility.** Direct mode is **wire-compatible with version 20**: `DOOR_PROTO` is still 20, the preamble tag `ZMPL`, every control / data frame unchanged (test S24 asserts it). Both sides in one session should still use
  the same version (the README says so; the new panel texts and the Steam mode need 21 everywhere). The **loader is byte-identical to version 20** (SHA-256 ADD0C1114B48340D71A1CB4218120A6B9FC7ECF79ED74DFFD88C2EA870D8AE57).

## 2. Decisions, and where I deviated from the brief

1. **Lobby decision: both ways, with a fallback.** The brief left "RequestLobbyData / GetLobbyData before joining, or join-then-check" open. The first answer is `RequestLobbyData` (the documented call for "I have a lobby ID and do not
   want to join", answered by callback 505 on the real guest capture for the joined lobby; for a not-yet-joined friends-only lobby it is **unverified**). If Steam answers with data, that decides. If Steam does not answer within 2.5 s or answers
   "failed", the mod does **join-then-check**. Reason: the single riskiest belief (assumption A2) would otherwise turn every mod invite into a game-side join that can never work.
2. **A non-mod invite can arrive up to about 3 s late** (2.5 s hold, or hold + a short look-in join when Steam gives no answer). The game's own 2-player Steam co-op behaves as before otherwise; the replayed callback is
   byte-identical. I accepted the delay because the alternative (not holding) cannot tell the two apart.
3. **Per-member source addresses 127.77.0.x on the host.** The front door's caps (4 unfinished connections / 2 unauthenticated control links per source, 10 failures pause a source) would otherwise be shared by all
   Steam guests under 127.0.0.1 and one misbehaving guest could pause the others. If binding the source address fails, the connection is made from 127.0.0.1 and a log line says so.
4. **The guest's game connects to the tunnel listener, not to the port the host announces.** The host's SLOT answer carries the host's front-door port (a loopback port on the *host's* PC). On one PC that happens to
   work by accident, on two PCs it would fail. Found by the live test against the fake hub (the front door logged a connection from 127.0.0.1); `steer_connect` now keeps a Steam guest on its own listener, and the live test
   asserts that **no** front-door connection comes from 127.0.0.1.
5. **Key: random per session, sent in WELCOME**, front-door key check unchanged for direct mode and active in Steam mode too (the tunnel connects like any guest). No password is typed or shown in Steam mode.
6. **Lobby type 1 (friends-only) by default**, the type the game itself uses with the same invite dialog (known to work on this stack); `steam_lobby = invite` gives type 0 (private).
7. **No auto-restart of broken Steam sessions** (flag 32 not set): a restarted session could drop messages in the middle of a TCP-like stream. A broken session ends the tunnel and the existing "dropped connection" handling
   runs; rejoining means accepting a new invite.
8. **Dev-only fake Steam is compiled into the DLL** (`steamnet_fake.h`, active only with `ZAR_STEAM_FAKE`). I preferred a tested real-window path to a separate test build whose code would differ from what ships.
   It costs about 100 lines of inert code and one environment variable nobody has a reason to set.
9. **`timeBeginPeriod(1)`** while a Steam session runs (process-wide timer request, undone at the end), so the socket worker's `Sleep(1)` is about 1 ms. Without it a tunnel hop could add up to 15 ms.
10. **Not done on purpose:** blocking the game's own `CreateLobby` while the mod hosts (the game's INVITE FRIEND button would `coop_leave` first, ending the mod's session: that is the game's behaviour for direct hosts too),
    reconnecting guests automatically, `SetLobbyMemberLimit` (the lobby is created with 8).

## 3. Source map

`src\mod\steamnet.h` (pure core: frames, streams, peers, lobby / invite state machine, callback filter, wrapper logic; no Windows, no Steam header), `steamnet_sock.h` (Winsock side of the tunnel's sockets),
`steamnet_win.h` (resolution + verification + the SnSteam table over steam_api64.dll, worker thread), `steamnet_fake.h` (dev-only fake Steam client), `steamobs_win.h` (wrappers: GetNext / FreeLast / Close changed),
`runtime.h` (API, controller, teardown, panel snapshot), `ui.h` / `ovlhook.h` (panel), `zarapi.h` / `rtapi.h` (API / fail codes / debug commands), `modcore.h` (settings, log policy), `zarhook.c` (include order, `steer_connect`,
wrapper installation for steamlog OR steam), `gameaddr.generated.h` (+ `G_PENDING_LOBBY`, inventory in `stage24\reporttool`). Tests: `src\test\steamnet-harness.c` (+ `fakesteam.h`), `steamobs-harness.c` (H10), `tests_s24.inc`,
`fakesteam-hub.c`, `src\live-test24.ps1`, `src\live-fake24.ps1`, `src\smoke-test24.ps1`.

## 4. Test evidence (this PC)

Offline (this PC, no game, no Steam):
* Unit tests (`src\test\run-unit.ps1`, all earlier suites + 78 new S24 checks): 19,258,901 checks, 0 failures; loop-back stub harness 123,846 checks, 0 failures; panel render harness 793 checks, 0 failures.
* Wrapper integration (`steamobs-harness.c`, now H1-H10): 386 checks, 0 failures (H10: foreign callbacks reach the game unchanged and in order, the mod's are freed and never returned, an injected invite is returned with the original bytes and its FreeLastCallback is not forwarded, the game's CloseSessionWithUser on a tunnel peer is blocked, nothing consumed when the mode is off).
* Re-port tool (`stage24\reporttool\run-all-tests.ps1`): 151 inventory entries FOUND-SAME, all recipes agree, cross-checks, gameaddr-check, synthetic and mutation tests: all passed.
* **Steam-mode harness** (`src\test\steamnet-harness.c`: real tunnel core, real socket side, real portmux door + session table, fake Steam): 158 checks, 0 failures, three consecutive runs with the socket worker on its own thread, and one single-threaded run. Host + 1 guest (no delay), host + 2 (10 ms one way), host + 7 (20 ms), host + 2 with a 48 KiB Steam send buffer: every guest does the mod's own handshake (preamble, hello with the key, slot, assignment; "guest 1 is still joining" retries included) and exchanges a scripted frame stream of about 200 KB in each direction, byte-exact (host side and guest side verified; 7 guests: 1,541,688 B host -> guests and 1,572,983 B guests -> host in 270 / 292 Steam messages); guest indices exactly 1..N; the front door saw one distinct source address per guest; no tunnel message larger than 16,393 bytes; no protocol error on the good paths; at most 199,850 bytes in flight per direction. Peer loss: a guest PC vanishing closes its connections at the front door and frees its session seat, the others are unaffected; the host vanishing fails every guest (`lost`) and closes their local sockets. Non-mod invite: held, data fetched, handed to the game once with the original lobby / friend bytes; unanswered data request: look-in join, leave, hand-over; foreign callbacks in order. Mod lobby of another version: reported, not joined, not passed on. Fuzz: 2,000,000 random buffers through the frame parser; a garbage storm from a member (peer dropped after more than 16 errors); eight targeted bad frames; an oversize message; 200,000 random callbacks into the filter (nothing outside the mod's ids consumed). Back-pressure: a stalled reader holds the sender back (6 MiB script not pushed through), buffers stay below window + one chunk, `LimitExceeded` sends are retried without loss.

Live on this PC, real Steam (`src\live-test24.ps1`, run from `game-copy`, one account, no invite sent, no foreign lobby joined except a made-up lobby id in section H): sections A-G pass (observer unchanged, wrappers without log, steam=0 / steamlog=0 switches, loader, role off). Section F: Steam mode READY (all functions resolved from steam_api64.dll, accessors matchmaking 009 / friends 018 / user 023 / messages 002 / utils 011), `hoststeam` creates the lobby in about 0.3 s (`lobby created ... data zmpl=21 set (read back)`), every listener is on 127.0.0.1, the game's own co-op log shows no Steam event, 4 of the mod's callbacks consumed in the real pump, `leave` leaves the lobby and closes every socket, a second host start works. Section H: `+connect_lobby` is taken before the game reads it and handed back unchanged when no mod lobby can be confirmed (real Steam answered "failed" for the made-up lobby in one run and refused the request in another; the look-in join ended with the lobby handed back after 0.4 s / 5 s).

Live on this PC, real game windows against the fake Steam hub (`src\live-fake24.ps1`, throwaway copy of game-copy): host + 2 guests joined by hub-delivered invites, 38 checks, 0 failures: host listens on 127.0.0.1 only; guests join through the tunnel (indices 1 and 2); **no front-door connection came from 127.0.0.1** (all from 127.77.0.x); the host game accepted guest 1 and logged a normal guest session; roster, latency table and 4 tunnel streams (control + game per guest); an extra guest leaves and re-joins by a new invite; a vanished PC is removed; the host leaving makes the guest fail with host-gone; no listener left. This test found two real bugs that the offline suite could not (controller thread not started for an invite-only guest; the guest's game connecting to the host's announced port instead of its tunnel listener), both fixed.

Regression: direct host + 2 guests loop-back smoke test (`src\smoke-test24.ps1`) 30 checks, 0 failures.

## 5. Assumptions that could not be tested without a second account, ranked by risk (highest first)

| # | Assumption | If it is wrong, what you will see | Where to look |
|---|---|---|---|
| A1 | **Steam delivers the guest's first tunnel message (HELLO, channel 21) to a host that has not accepted a session yet, raises a session-request callback (1251) for it, and delivers the message after the mod's `AcceptSessionWithUser`.** Observed for the game's own channel-0 flow (host log of the capture: session request, accepted, Hello processed); assumed identical for channel 21. | Guest stops at "contacting the host through Steam" and fails after 10 s (`the host did not answer the hello within 10 s`). Host log has `member joined` but no `session request from lobby member`, or has it but no `hello from`. | host: `STEAMNET session request`, `hello from`; guest: `welcome received` |
| A2 | **`RequestLobbyData` on a friends-only lobby the guest has not joined returns the lobby's data (callback 505, success) within 2.5 s.** Fallback if not: join-then-check (section 2.1). | Guest log: `no lobby data answer ... within 2500 ms` then `joining the lobby to look at it`; works but is slower. If *both* fail the invite is handed to the game and nothing mod-related happens (guest log: `not a mod lobby ... passed to the game`) although the host's lobby has `zmpl`. | guest: `STEAMNET invite for lobby#` lines |
| A3 | **A lobby created with `CreateLobby(1, 8)` + the Steam invite dialog behaves for invitees like the game's own (1, 2) lobby**: the friend gets the invite, accepting it delivers callback 333 to the running game. | Friend gets no invite / cannot join: host log shows `lobby created` and `invite dialog opened` but no `member joined`; guest log has no `invite accepted in Steam`. | both |
| A4 | **Callback struct layouts** used by the filter: 333 {lobby, friend}, 504 {lobby, perms, locked, response @16}, 505 {lobby, member, success @16}, 506 {lobby, user, actor, state @24}, 703 {call, id, size}, 1251 {identity type 16, size 8, id @8}. Mostly confirmed by the real capture (333, 503/504/505 sizes, 703) and the game's own decoding (506 state @0x18, 1251 identity); 505's success byte and 512 are not. | The mod fails to recognise its own callback: it reaches the game (harmless) and the join stalls. | observer log `CB id=…` lines |
| A5 | **Session-failed details** (state @176, end reason @180 of `SteamNetConnectionInfo_t`, recalled). Only used for a log line. | Wrong numbers in the `session failed for` log line. | host / guest |
| A6 | **Throughput / latency of reliable ISteamNetworkingMessages with 16 KiB chunks and a once-per-frame pump** is good enough for the lockstep game (each hop waits for the other side's next frame, about 16 ms at 60 fps, plus Steam's relay RTT). The game adapts its input delay from RTT, but only a real run shows whether play feels fine. | Stutter, input delay; look at `STEAMNET stats` (worst round trip, send failures) and the panel's ping column. | both |
| A7 | **Steam does not deliver tunnel frames reordered or twice on one session/channel** (the core drops a stream on any sequence gap). | `protocol error ... DATA out of sequence`, streams reset. | `STEAMNET protocol error` |
| A8 | **`AcceptSessionWithUser` for a lobby member while the game is in a direct host session has no side effect on the game** (the game polls channel 0 and only ever accepts for its own Steam link). | Host game shows odd Steam events in its own co-op log. | host game log (`coop-*.txt` in the game's logs folder) |
| A9 | **The Steam overlay's invite dialog is available** (`IsOverlayEnabled`) in the player's setup. | Panel: "The Steam overlay is not available ..."; host log `invite dialog NOT opened`. | host |
| A10 | **The member list is current when a session request arrives**; if the request overtakes the lobby update, the 8 s watch accepts it late. | `session request from user#N, not in the lobby (yet)` then `accepted late` (fine) or `never appeared in the lobby` (the guest waits, then times out). | host |
| A11 | Steam keeps the lobby and sessions alive for the length of a play session without the game's own Steam link existing. | `member left: ... (disconnected)`, `session failed`, tunnel lost mid-game. | both |
| A12 | The game window does not stop its frame loop (and with it the mod's per-frame pump) while minimised / unfocused during a session. | Tunnel stalls while a window is in the background. | `STEAMNET stats` rates drop to 0 |

Verified on real Steam on this PC (one account, no second member): `CreateLobby` -> call result and `LobbyEnter` consumed by the mod and absent from the game's own co-op log; `SetLobbyData` / `GetLobbyData` read-back;
`SetLobbyJoinable`; `LeaveLobby`; the manual-dispatch consuming wrapper inside the real game's callback pump (4 consumed, 13 passed unchanged in the first run); the accessors found by export scan
(matchmaking 009, friends 018, user 023, messages 002, utils 011 = what the game asks for); a second host start after the first; `+connect_lobby` taken by the mod before the game and handed back unchanged.

## 6. Two-person test script (you + one friend, 2 players)

Preparation (both): version 21 zip unpacked into the game folder, Steam running and logged in, **the Steam overlay on for this game** (Steam > right-click the game > Properties > General), the two of you are Steam friends,
the game started from Steam and sitting on the start menu. Keep the folder `mods\zar-multiplayer\logs` open; after each step note the time.
Tell your friend what to click, and agree on a word for "it did not work".

**Host (you):**
1. Press Ctrl+Shift+O (or click MULTIPLAYER MOD, top-left). Click **HOST WITH STEAM**.
   Should appear: "Starting to host with Steam...", then "Steam: lobby open, 1 player" and the Steam overlay's invite window (friends list).
   Log lines in `zar-multiplayer-<number>.log`: `STEAMNET creating a lobby (type 1, max 8 members)`, `STEAMNET lobby created: lobby#1 (max 8), data zmpl=21 set (read back)`, `STEAMNET invite dialog opened for lobby#1`.
   - FAIL: panel says "Steam could not create the multiplayer lobby" -> `STEAMNET FAILED (lobby)` / `(timeout)`. FAIL: "The Steam mode is not available" -> `STEAMNET: Steam mode DISABLED` and its reason. FAIL: invite window does not open and the log says `invite dialog NOT opened: the Steam overlay is not available`.
2. In the Steam window pick your friend and invite them.
**Guest (friend):**
3. A Steam notification "invited you to play" appears (or open the Steam chat). Click **Join / Accept** while the game is running on the start menu. Do nothing else for 10 seconds.
   Panel / launcher: "MULTIPLAYER: JOINING..." then "CONNECTED THROUGH STEAM 2 players", "You are player 1".
   Guest log, in this order (success): `STEAMNET invite accepted in Steam: lobby#1`, `STEAMNET invite for lobby#1: a mod lobby ("zmpl" = 21)`, `STEAMNET joining lobby#1`, `STEAMNET entered lobby#1 (owner user#1(lobby-owner)): hello queued`,
   `STEAMNET welcome received from user#1(lobby-owner): tunnel ready`, `STEAMNET stream ... sid=1 open`, `API: Steam tunnel ready`, `API: joined as guest 1 (2 players)`.
   Host log (success): `STEAMNET member joined: user#1`, `STEAMNET session request from lobby member user#1: accepted (1)`, `STEAMNET hello from user#1: protocol 21 ok, welcome sent`, `STEAMNET stream user#1 sid=1 open`,
   `FRONT: control connection from 127.77.0.10 accepted`, `FRONT: guest 1's data connection from 127.77.0.10 authenticated`, `G1 relay: the host game accepted guest 1's authenticated connection`, `ROSTER 2 player(s)`.
   Which line is missing tells how far it got:
   | last good line | means |
   |---|---|
   | guest: nothing about `invite accepted` | the game never saw the invite callback (invite accepted while the game was not running? then look for `launch argument +connect_lobby`) |
   | guest: `invite ... not a mod lobby ... passed to the game` although the host's lobby says zmpl | assumption A2 failed both ways |
   | guest: `joining lobby#1` but no `entered` | Steam refused / timed out the lobby join (`FAILED (join)`; the response number is in the line) |
   | guest: `entered ... hello queued`, host: no `session request` | A1 (session request not raised) |
   | host: `session request ... accepted` but no `hello from` | A1 (message not delivered after accept) |
   | host: `hello from` ok, guest: no `welcome received` | WELCOME not delivered back (check guest `session failed`) |
   | both ready, no `FRONT: control connection` on the host | the host's local connect failed (`could not connect to the front door` stream reset in the host log) |
   | `send to user#N failed: result R` | Steam refused a send (R is Steam's EResult; one or two at start is normal back-pressure) |
   | `session failed for user#N: Steam state S, end reason R` | Steam ended the session: send us S and R |
   | `no message from user#N for 25000 ms` | the other PC went silent (window minimised? crashed?) |
4. Host: set up a normal co-op game (loadout, READY, start) and play 2 minutes. The panel's ping column should show a value, and `STEAMNET stats 10s: ...` lines appear in both logs (tx / rx msg/s, worst round trip in ms, send failures 0, protocol errors 0).
5. Guest: LEAVE. Host: the game ends the 2-player session when its first guest leaves (the game's own behaviour); panel says the session ended. Host: STOP HOSTING if the panel still shows it. Then HOST WITH STEAM again to check a second start.
6. Send us from **both** PCs: the newest `zar-multiplayer-<number>.log` and `zar-steam-observe-<number>.log` (no Steam IDs, no names, no addresses in them), and what you saw on screen, with the time.

Also try once: the friend accepts an invite **while hosting nothing and with the game's own Invite Friend** (host uses the game's normal co-op menu, not the mod): the friend's game must behave exactly as in version 20 (the invite is held at most about 3 s, the guest log says `not a mod lobby ... passed to the game unchanged`). This tests that the game's own Steam co-op is untouched.

## 7. Three-player script (you + two friends)

1. Do steps 1-4 above with friend A. Check the host panel shows 2 players.
2. Invite friend B from the panel's **INVITE FRIENDS** button (no new lobby is created: the host log shows `invite dialog opened` again and a second `member joined`). Friend B accepts.
   Expect for B: "You are player 2". Host log: a second `session request ... accepted`, `hello from user#2`, `FRONT: control connection from 127.77.0.11 accepted`, then
   `FRONT: data connection from 127.77.0.11 bound to guest 2`. Host panel: 3 players with names, latency for both guests.
   If B gets "the host is letting another player in. Try again in a few seconds" at first, that is the normal "guest 1 is still joining" answer; the mod retries by itself.
3. Everybody plays a battle for 2-3 minutes (this also exercises the relay's merged mode over the tunnel). Watch `STEAMNET stats` on the host: `2 peer(s), 4 stream(s)` (control + game connection per guest).
4. Friend B LEAVES and accepts a new invite: back to 3 players (extra guests can leave and rejoin; friend A leaving ends the session by the game's own rule).
5. Host presses STOP HOSTING: both guests should show "The host left or the connection was lost" within a few seconds, and their logs `the connection to the host was lost`.
6. Send all three pairs of logs.

## 8. Known limits

* Guest 1 leaving ends the whole session (the game itself ends its co-op when its own partner goes; same as the direct mode).
* A Steam session that breaks ends the tunnel; the player must accept a new invite.
* Both PCs need Steam online. Steam's relay network is used for NAT traversal by Steam itself; the mod does not call `InitRelayNetworkAccess`.
* While the mod hosts through Steam, pressing the game's own INVITE FRIEND button would end the session (the game calls `coop_leave` first). Use the panel's INVITE FRIENDS.
* The first Steam guest is "guest 1" (the game's own partner slot), exactly as in direct mode.
