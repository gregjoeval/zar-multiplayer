# Stage 13 - role = steam-observe (Stage 0 of the Steam-path evaluation): notes

Mod version 12.0. Sources: `stage13\src\mod\steamobs.h` (pure decoding / tokens / rate limits / statistics), `steamobs_win.h` (wrappers, slot verification, patching), `zarhook.c` (role plumbing, log file),
tests `stage13\src\test\tests_s13.inc` (unit, in test.exe) and `steamobs-harness.c` (wrappers on a synthetic import table). Tags: **[disasm]** read in steam_api64.dll / the exe, **[live]** seen in the live globe-screen run,
**[recalled]** from memory of the Steamworks headers (only ever LOGGED, never acted on), **[test]**.

## What is patched (19 slots of the exe's own import table, data only)
InitFlat, ManualDispatch Init / RunFrame / GetNextCallback / FreeLastCallback / GetAPICallResult, Matchmaking CreateLobby / JoinLobby / LeaveLobby / GetNumLobbyMembers / GetLobbyMemberByIndex / GetLobbyOwner,
Friends ActivateGameOverlayInviteDialog, User GetSteamID, NetworkingMessages Send / Receive / Accept / Close, NetworkingUtils SetGlobalConfigValueInt32. RVAs from `stage12\analysis\evidence-exe-steam-iat-slots.txt`.
Before patching, so_install checks per slot: the import is where the investigation put it (RVA), the slot still holds `GetProcAddress(steam_api64.dll, name)`, and the code sections reference it only through `FF 25` (jmp [rip+x]) thunks
(at least one, no other rip-relative use). Any deviation: nothing is patched, the reason is the log line `INSTALL REFUSED ...` [test: 12 refusal cases in the harness]. [live] INSTALL OK on the game copy (exe SHA-256 E297BC7D...).

## Layout sources
| structure | fields used | source |
|---|---|---|
| SteamNetworkingIdentity | i32 type @0 (16 = SteamID), i32 size @4, u64 id @8 | [disasm] SteamAPI_SteamNetworkingIdentity_GetSteamID64 in steam_api64.dll: `cmp [rcx],0x10 ; mov rax,[rcx+8]`; game buffer 0x88 bytes |
| SteamNetworkingMessage_t | m_pData @0, m_cbSize @8, identity @0x10 | [disasm] the game's receive loop (stage 12 notes) |
|  | m_pfnRelease @0xb8 | [disasm] SteamAPI_SteamNetworkingMessage_t_Release = `jmp [rcx+0xb8]` (new in stage 13; consistent with identity 0x88 at 0x10, then conn user data 0x98, time 0xa0, message number 0xa8, free-data fn 0xb0) |
|  | m_conn @0xc, m_usecTimeReceived @0xa0, m_nMessageNumber @0xa8, m_nChannel @0xc0, m_nFlags @0xc4 | [recalled]; the log carries a self-check line (channel field == requested channel) |
| CallbackMsg_t | i32 user @0, i32 id @4, u8* param @8, i32 cub @0x10 | [recalled]; the game reads the same fields; [live] ids / sizes plausible (703 size 16 etc.) |
| LobbyCreated 513 / LobbyEnter 504 / GameLobbyJoinRequested 333 / LobbyChatUpdate 506 | result,lobby / response @0x10 / lobby,friend / flags @0x18 | [disasm] offsets the game itself reads (stage 12 section 1.3); remaining fields [recalled] |
| SessionRequest 1251 | identity @0 | [disasm]/[recalled] |
| SessionFailed 1252 | identity @0, connection state @0xb0, end reason @0xb4, end-debug text @0xb8 | [recalled] (SteamNetConnectionInfo_t). The remote IP field (@0x94) is deliberately never read |
| SteamAPICallCompleted 703 | u64 call @0, i32 callback @8, u32 cub @12 | [recalled]; [live] values plausible (completed ids 1296 / 2101) |

## Privacy mechanisms (all in steamobs.h, all unit-tested, plus fuzz with planted ids)
Steam IDs: per-run tokens `user#N` / `lobby#N` (+ `(self)` from GetSteamID, `(lobby-owner)` from GetLobbyOwner), never a number. Hex dumps: every 8-byte window that looks like a SteamID64 becomes a token (also windows
straddling the print limit), every run of 5+ printable characters becomes `<text:N>`. Hello: only the first 17 bytes (kind, protocol, build, name length) are dumped, Note only 5. Callback/handle values that look like ids are masked.
SessionFailed end-debug text: printable only, digits replaced by `#`. Command line: only whether `+connect_lobby` is present. Exe: file name only. No folders anywhere. [live] log of the globe run contains no path / name / id.

## Findings about the stage 12 investigation / the toolchain
* Everything in sections 1.1 and 3 that could be checked live held: all 19 slots found at the stated RVAs, only thunks reference them; `SetGlobalConfigValueInt32` is called twice with (10, 0x100000) and (11, 0x100000) right after InitFlat/ManualDispatch_Init [live].
* The game pulls MANY more callback ids than the lobby ones (relay network status 1281 with text, auth status 1222, 1040xxx, 1100xxx, persona 304, ...) already at the globe screen; the pump is not idle [live]. They are logged as `CB id=N size=S unknown first32=...` (first 5 per id, then counted).
* ManualDispatch GetNextCallback in steam_api64.dll returns false unless ManualDispatch_Init ran (global flag) [disasm]; `PUMP ManualDispatch_Init called` shows the order.
* Stage 12 suggested wrapping Stage 0 hook bodies in `__try`. With this toolchain (llvm-mingw clang 23) a `__try/__except` only catches faults raised inside CALLED (non-inlined) functions; a faulting plain load or an inlined `memcpy` in the try body is
  NOT caught [test: small programs; the process dies]. The v11 mod uses `__try` in many places (zarhook.c, curhook.h); where the body only does loads / inlined copies the guard is inert. v12 does not rely on it for the observer (ReadProcessMemory on the own
  process for every read of game memory; proven in harness H5 with unmapped / partial / NULL pointers). The v11 code was NOT changed (wire/behaviour compatibility), but its guards should not be trusted as a safety net.
* Not determinable here (still open until the friend round): everything about a real lobby: callback order, whether the first message is held until Accept, flags meaning, size limits, RTT.

## Rate control summary
Individually logged always: Hello, Ready, Start, Plan, Plan_Edit, Plan_Want, Where, Rules, Map_*, Bye, Retry, Note, unknown / empty kinds, any non-success send result (first 60 per result code, then counted + one notice line), any message >= 64 KiB.
Summarised (first 5 per kind and direction individually, then one `SUM tx|rx` line per second): Seal, Cmd, Hash, Speed, Resume, Ping, Pong, Cursor, Mark, Menu_Off. Unknown callback ids: first 5 per id; SteamAPICallCompleted: first 30; GetAPICallResult: lobby ones always, others first 20.
Statistics `STATS ...` every 60 s (driven by the wrapper calls) and at process exit (DLL_PROCESS_DETACH; not written if the process is killed). Log file cap 8 MB (+1 MB reserve for summaries), rotation 12 files / 40 MB of the `zar-steam-observe-*.log` kind.

## Concurrency
One critical section around the observer state; wrappers use `TryEnterCriticalSection` and only count (`events not logged (observer busy on another thread)` in STATS) when it is taken by another thread; the original Steam function is always called outside the lock;
the thread's last-error value is that of the original (restored after logging). Harness H6: re-entrant originals, 8 threads x 20000 calls, all results equal to the reference, no deadlock.

## Tests run (stage13)
Full existing suite + 152 new checks (tests_s13.inc): ALL PASSED (17,777,561 checks); stub-harness (MinHook): 123,801 checks / 0 failures; steamobs-harness: 317 checks / 0 failures.
Live, no UI: one instance from game-copy with ZAR_ROLE=steam-observe for 30 s at the globe screen (INSTALL OK, pump lines, config calls, final statistics, clean close); role=off instance: only logs\zar-coop-off.txt; role=host + 2 guests over TCP: same SLOT / SESSION / ROSTER behaviour as stage 11.
Untested: everything involving a real Steam lobby, Invite Friend, session accept, real message traffic, a friend's PC.
