# Steam mode

Built in stage 24 (mod 21.0); unchanged in 21.1 except that `ZAR_STEAM_FAKE` / `ZAR_STEAM_NO_OVERLAY` now exist only in the `-Dev` build.

**Status: tested on one PC only. Nothing has run between two PCs or two Steam accounts.** Section 5 lists what is assumed, not known.

Background notes in `history\`: `stage12-steam-transport.md` (the game's own Steam path), `stage18-runtime-role.md` (host / join at run time), `stage21-one-port.md` (front door), `stage19-overlay.md` (panel). Real captures of a 2-player Steam session informed the design; they are not in the repository.

## 1. Design

```
 HOST PC                                                    GUEST PC
 game (direct host, listener 127.0.0.1:eph)                 game (joins 127.0.0.1:<tunnel listener>)
   ^ accept substitution (stage 21)                           |  steer_connect keeps it on the local listener
 front door 127.0.0.1:<port>  <-- per-member local TCP -->  tunnel listener 127.0.0.1:<port>
   (portmux.h + session.h)                                    |
 tunnel core (steamnet.h) === ISteamNetworkingMessages, channel 21, reliable === tunnel core
   Steam lobby (friends-only, 8, data zmpl=21)                joins the lobby after reading its data
```

The game keeps its direct link and the relay / front door / session code is unchanged. The Steam layer only supplies TCP connections: on the host it *connects* to the front door, on the guest it *accepts* on a loopback listener.

**Host** (panel HOST WITH STEAM; API `zar_host_steam`; debug `hoststeam`)
* Runs the normal host start with `lan = 0`: every listener stays on 127.0.0.1, so there is **no public port**.
* Creates a lobby on the main thread with `CreateLobby(1 = friends-only, 8)`. Setting `steam_lobby = invite` makes it type 0 (private).
* Sets lobby data `zmpl = 21` (and reads it back), calls `SetLobbyJoinable(true)` and opens the invite dialog. The dialog is skipped, with a log line, if `IsOverlayEnabled` is false.
* Connects each lobby member from its own source address, `127.77.0.<10+slot>`, so the front door's per-source limits apply to each guest separately.
* Generates a random key for each session. The key travels only inside the tunnel (in the WELCOME frame) and is never shown, stored or logged.

**Guest**
* An invite is **held**. It arrives either as callback 333 (`GameLobbyJoinRequested`) or as `+connect_lobby`, which the mod takes from game global `0x6C8308` (`G_PENDING_LOBBY`) just before the game reads it.
* The mod then calls `RequestLobbyData` (answered by callback 505) and waits up to 2.5 s:
  * `zmpl = 21`: a mod lobby. The mod joins it, sends HELLO to the owner, receives WELCOME with the key, opens the local listener and runs the normal join against it.
  * A different `zmpl`: a mod lobby of another version. It is not joined and not passed to the game; the panel says "different mod version".
  * No `zmpl`: the invite is handed back to the game byte for byte (re-injected callback, or the restored global).
  * No answer, or "failed": the mod joins the lobby to read its data, and if it is not a mod lobby, leaves at once and hands the invite back.

**Tunnel**
* One Steam message carries one frame, on channel 21 (the game polls only channel 0). Flags are 9 (reliable + no-nagle), deliberately without auto-restart.
* Frames: HELLO, WELCOME, OPEN, DATA, CLOSE (FIN / RESET), CREDIT, PING, PONG. Layouts are in the header of `steamnet.h`.
* DATA chunks are at most 16 KiB. Each stream has exact sequence numbers and its own flow control (a 256 KiB window, 16 KiB credits), and several streams share one Steam session.
* When a Steam send fails, it is retried on the next frame and counted.
* A peer is lost when it has been silent for 25 s, sends have failed for 8 s, or Steam reports `SessionFailed`, or `LobbyChatUpdate` reports it left. A ping goes out every 4 s.
* When a peer is lost on the host, its streams close and the front door handles them as ordinary dropped connections. On the guest, everything closes and the existing "host gone" path reports it.

**Callback filter.** The game never sees the mod's Steam traffic.
* `GetNextCallback` is wrapped by `sn_wrap_next`, which first logs through the observer and then asks `sn_cb_filter` whether the callback is the mod's.
* The mod consumes:
  * 504 / 505 / 506 / 512 for its own lobby, including one it left a few seconds ago;
  * 703 for its own `CreateLobby` / `JoinLobby` calls;
  * 1251 session requests from lobby members (it accepts these itself); a request from a non-member is passed to the game and watched for 8 s;
  * 1252 session failures of tunnel peers;
  * 333 while an invite is held.
* Everything else is passed on unchanged and in order.
* The game's `CloseSessionWithUser` on a tunnel peer is blocked.
* The mod calls the `steam_api64.dll` exports directly, so its own calls bypass the wrappers.

**Steam API resolution**
* Functions the game does not import are resolved by name.
* Versioned interface accessors are found by scanning the export table, preferring the versions the game uses (matchmaking 009, friends 018, user 023, messages 002, utils 011).
* If anything is missing, null or invalid, only Steam mode is disabled (`STEAMNET: Steam mode DISABLED ...` in the log, with the reason shown in the panel).

**Threads.** All Steam calls run on the game's main thread, from the frame hook `mt_pump` -> `sn_main_tick`. One worker thread serves the sockets (`Sleep(1)` with `timeBeginPeriod(1)` while a session runs). A single lock guards the core.

**Panel**
* Home: HOST WITH STEAM, shown greyed out with the reason when Steam mode is unavailable.
* Host view: "Steam: lobby open, N players", INVITE FRIENDS, the roster and STOP HOSTING. There is no password or port.
* Guest view: a joining status, then "CONNECTED THROUGH STEAM", or the failure reason (`steam-unavailable`, `steam-lobby`, `steam-join`, `host-version`, `full`, `host-gone`).

**Settings**
* `steam = 1` (`ZAR_STEAM`) and `steam_lobby = friends | invite` (`ZAR_STEAM_LOBBY`).
* Dev only: `ZAR_STEAM_NO_OVERLAY=1`, `ZAR_STEAM_FAKE=<port>:<node>` (a fake Steam hub), and the debug commands `hoststeam`, `steaminvite`, `steamstate`.

**Logging**
* Lines start with `STEAMNET` in `zar-multiplayer-<pid>.log`.
* Steam IDs appear only as per-run tokens (`user#N`, `lobby#N`, `(self)`, `(lobby-owner)`). Names and the key are never logged.
* While traffic flows, a stats line is written every 10 s (msgs/s, bytes/s, peers, streams, worst round trip, send failures, drops, protocol errors).

**Compatibility.** Direct mode is wire-compatible with version 20 (`DOOR_PROTO` 20, preamble `ZMPL`; test S24 checks this). The loader is byte-identical to version 20. Steam mode needs 21 on every PC.

## 2. Decisions

1. **Lobby check: `RequestLobbyData` first, join-then-check as fallback.** Whether `RequestLobbyData` works on a friends-only lobby you haven't joined is unverified (A2). Without a fallback, every mod invite would fail if it doesn't.
2. **Non-mod invites can be delayed up to about 3 s.** Holding the invite is the only way to tell the two kinds apart. The replayed callback is byte-identical.
3. **Per-member source addresses (127.77.0.x).** Otherwise every Steam guest would share one set of front-door limits (4 unfinished connections and 2 unauthenticated control links per source, with a pause after 10 failures), so one bad guest could block the rest. If binding fails, the connection falls back to 127.0.0.1 and a line is logged.
4. **The guest's game connects to its own tunnel listener, not to the port the host announces** (`steer_connect`). The announced port is a loopback port on the host's PC, so it only worked by accident on one PC. The fake-hub test found this and now asserts it.
5. **Random per-session key, sent in WELCOME.** The front-door key check stays active in Steam mode. No password is shown.
6. **Lobby type 1 (friends-only) by default**, the same as the game's own lobby. Use `invite` for type 0.
7. **No auto-restart of broken sessions.** A restart could drop messages in the middle of a stream. A broken session ends the tunnel instead.
8. **The fake Steam (`steamnet_fake.h`) is compiled in, but only in `-Dev` builds.** That way the real-window tests run the same code that ships.
9. **`timeBeginPeriod(1)` while a session runs.** Without it, each tunnel hop could add up to 15 ms.
10. **Deliberately not done:** blocking the game's own `CreateLobby` while hosting, automatic guest reconnects, `SetLobbyMemberLimit`.

## 3. Source map

| file | role |
|---|---|
| `src\mod\steamnet.h` | pure core: frames, streams, peers, lobby / invite state, callback filter |
| `steamnet_sock.h` | Winsock side of the tunnel |
| `steamnet_win.h` | Steam API resolution and verification, worker thread |
| `steamnet_fake.h` | dev-only fake Steam client |
| `steamobs_win.h` | import wrappers (GetNext / FreeLast / Close) |
| `runtime.h` | API, controller, teardown, panel snapshot |
| `ui.h`, `ovlhook.h` | panel |
| `zarapi.h`, `rtapi.h` | API, failure codes, debug commands |
| `modcore.h` | settings, log policy |
| `zarhook.c` | `steer_connect`, wrapper installation |
| `gameaddr.generated.h` | `G_PENDING_LOBBY` |

Tests: `src\test\steamnet-harness.c` (+ `fakesteam.h`), `steamobs-harness.c` (H10), `tests_s24.inc`, `fakesteam-hub.c`, `src\live-test24.ps1`, `src\live-fake24.ps1`, `src\smoke-test24.ps1`.

## 4. Test evidence (one PC)

* **Offline:** all unit suites pass, plus 78 new S24 checks, the wrapper harness H1-H10 and the retarget tests.
  * The Steam-mode harness runs the real tunnel core, sockets and front door against a fake Steam: host + 1 / 2 / 7 guests (0-20 ms delay), byte-exact in both directions.
  * It also covers peer loss, non-mod invite hand-back, frame-parser fuzzing (2M buffers), callback-filter fuzzing (200k) and back-pressure.
* **Real Steam (`live-test24.ps1`, one account):**
  * All accessors resolve, and the lobby is created in about 0.3 s with its data read back.
  * Every listener stays on loopback, and the mod's callbacks never reach the game's co-op log.
  * Leaving and a second host start both work.
  * `+connect_lobby` is taken and handed back unchanged.
* **Real game windows against the fake hub (`live-fake24.ps1`):** host + 2 guests, 38 checks. This found and fixed two bugs the offline suite missed: the controller thread was not started for an invite-only guest, and the guest's game connected to the host's announced port.
* **Regression:** `smoke-test24.ps1` (direct host + 2 guests) passes.

## 5. Untested assumptions, highest risk first

| # | Assumption | If wrong, you will see | Where to look |
|---|---|---|---|
| A1 | Steam raises a session request (1251) for the guest's first channel-21 message and delivers it after `AcceptSessionWithUser`. This is seen for the game's own channel 0. | Guest stuck at "contacting the host", fails after 10 s. Host has `member joined`, but no `session request` or no `hello from`. | host `STEAMNET session request`, `hello from`; guest `welcome received` |
| A2 | `RequestLobbyData` on an unjoined friends-only lobby answers (505, success) within 2.5 s. | Slower: `no lobby data answer ...` then `joining the lobby to look at it`. If the fallback fails too: `not a mod lobby ... passed to the game`. | guest `STEAMNET invite for lobby#` |
| A3 | A `CreateLobby(1, 8)` lobby plus the invite dialog behaves like the game's own (1, 2) lobby: the friend gets the invite and callback 333 fires. | Host logs `lobby created` and `invite dialog opened` but never `member joined`. | both |
| A4 | Callback layouts: 333 {lobby, friend}, 504 response @16, 505 success @16, 506 state @24, 703, 1251 identity. The 505 success byte and 512 are unconfirmed. | The mod misses its own callback and the join stalls. | observer log `CB id=` |
| A5 | Session-failed details are at state @176 and end reason @180 (recalled, not verified). | Wrong numbers in the `session failed for` log line only. | both |
| A6 | Reliable messages with 16 KiB chunks and a once-per-frame pump are fast enough for the lockstep game. | Stutter or input delay; check `STEAMNET stats` and the ping column. | both |
| A7 | Steam never reorders or duplicates messages on a channel. | `protocol error ... DATA out of sequence`, streams reset. | `STEAMNET protocol error` |
| A8 | Accepting member sessions while the game is direct-hosting has no side effect on the game. | Odd Steam events in the game's co-op log. | host `coop-*.txt` |
| A9 | The Steam overlay is enabled. | "The Steam overlay is not available"; `invite dialog NOT opened`. | host |
| A10 | The member list is up to date when a session request arrives. The 8 s watch covers a race. | `not in the lobby (yet)` then `accepted late` (fine) or `never appeared` (the guest times out). | host |
| A11 | The lobby and sessions stay alive for a full play session without the game's own Steam link. | `member left ... (disconnected)`, `session failed` mid-game. | both |
| A12 | The game keeps running frames while minimised or unfocused. | The tunnel stalls in the background; stats rates drop to 0. | `STEAMNET stats` |

## 6. Two-person test (you + one friend)

**Prepare (both of you):**
* Unpack the version 21 zip into the game folder.
* Make sure Steam is running and the Steam overlay is on for this game (Properties > General).
* Be Steam friends.
* Start the game from Steam and leave it on the start menu.
* Keep `mods\zar-multiplayer\logs` open, and note the time after each step.

1. **Host:** press Ctrl+Shift+O and click **HOST WITH STEAM**.
   * You should see "Steam: lobby open, 1 player" and the invite window.
   * The log should show `STEAMNET lobby created: lobby#1 (max 8), data zmpl=21 set (read back)` and `invite dialog opened`.
   * If it fails, the log shows `STEAMNET FAILED (lobby)`, `Steam mode DISABLED` with a reason, or `invite dialog NOT opened`.
2. **Host:** invite your friend from the Steam window.
3. **Guest:** accept the invite while the game is on the start menu, then wait 10 s.
   * You should see "CONNECTED THROUGH STEAM 2 players" and "You are player 1".
   * Guest log, in order: `invite accepted in Steam`, `a mod lobby ("zmpl" = 21)`, `joining lobby#1`, `entered ... hello queued`, `welcome received ... tunnel ready`, `API: joined as guest 1`.
   * Host log: `member joined`, `session request ... accepted`, `hello from ... welcome sent`, `FRONT: control connection from 127.77.0.10 accepted`, `G1 relay: the host game accepted ...`, `ROSTER 2 player(s)`.

   The last good line shows how far the join got:

   | last good line | meaning |
   |---|---|
   | guest: no `invite accepted` | the game never saw the invite (if the game was started by the invite, look for `launch argument +connect_lobby`) |
   | guest: `not a mod lobby ... passed to the game` | A2 failed both ways |
   | guest: `joining` but no `entered` | Steam refused the join (`FAILED (join)` with the response number) |
   | guest: `hello queued`, host: no `session request` | A1 |
   | host: `accepted` but no `hello from` | A1 (message not delivered) |
   | host: `hello from`, guest: no `welcome received` | WELCOME lost (check the guest log for `session failed`) |
   | both ready, host: no `FRONT: control connection` | the host's local connect failed |
   | `send to user#N failed: result R` | Steam refused a send (one or two at the start are normal) |
   | `session failed ...: Steam state S, end reason R` | Steam ended the session; send S and R |
   | `no message from user#N for 25000 ms` | the other PC went silent |

4. Play a normal co-op game for 2 minutes. The ping column should show values, and `STEAMNET stats 10s:` should report 0 send failures and 0 protocol errors.
5. **Guest:** click LEAVE. The game ends the session (its own rule for guest 1). **Host:** click STOP HOSTING if it is still shown, then HOST WITH STEAM again to check that a second start works.
6. From **both** PCs, send the newest `zar-multiplayer-<n>.log` and `zar-steam-observe-<n>.log` (they contain no IDs, names or addresses), with notes on what you saw and when.

**Also try once:** invite through the game's own co-op menu instead of the mod. The guest log should say `not a mod lobby ... passed to the game unchanged`, and the game should behave exactly as without the mod.

## 7. Three-player test (you + two friends)

1. Do steps 1-4 with friend A.
2. Invite friend B with the panel's **INVITE FRIENDS** (this reuses the same lobby).
   * B should see "You are player 2".
   * Host log: a second `session request ... accepted` and `FRONT: data connection from 127.77.0.11 bound to guest 2`.
   * "Try again in a few seconds" at first is normal; the mod retries by itself.
3. Play a battle for 2-3 minutes. The host's stats should show `2 peer(s), 4 stream(s)`.
4. B leaves and accepts a new invite, which should bring the session back to 3 players.
5. **Host:** click STOP HOSTING. Both guests should show "The host left or the connection was lost" within seconds.
6. Send all three pairs of logs.

## 8. Known limits

* Guest 1 leaving ends the session (the game's own rule; the same in direct mode).
* A broken Steam session ends the tunnel; the player needs a new invite.
* Both PCs must be online with Steam. Steam handles NAT traversal itself; the mod does not call `InitRelayNetworkAccess`.
* The game's own INVITE FRIEND button ends a mod-hosted session (it calls `coop_leave`). Use the panel's INVITE FRIENDS instead.
* The first Steam guest is guest 1, the game's own partner slot, exactly as in direct mode.
