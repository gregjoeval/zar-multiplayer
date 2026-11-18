# Steam co-op path of the game, and a design for carrying the mod's N-player session over it

Static analysis only (no launch, nothing under Steam\ touched, game-copy\ read-only). Tags: **[disasm]** = read from llvm-objdump slices (saved next to this file as `dis-*.txt`); **[decompiled]** = Ghidra decompile in `stage2\ghidra\decomp\` (50E50.c, 44BF0.c, 97440.c); **[exports]** = export/import table of `steam_api64.dll` / the exe; **[inferred]** = my reading of the evidence; **[recalled, unverified]** = Steam behaviour from general knowledge, NOT established by these binaries.
All RVAs are relative to image base 0x140000000; game globals are `base + RVA`.

Evidence files in this folder: `evidence-exe-steam-iat-slots.txt` (the exe's 83 steam_api64 import slots), `evidence-steam-callsites.txt` (every `call` of a Steam thunk in the exe), `evidence-steam_api64-exports-relevant.txt`, `dis-*.txt`.

---------------------------------------------------------------------------------------------------

## 0. The decisive facts (short)

1. The game's Steam link is **message based, no length prefix, one co-op frame = one Steam message**, always **channel 0**, flags **0x28**, to exactly **one peer** (the global `peer SteamID64` @RVA 0x6c7c58). [decompiled+disasm]
2. The host's game accepts a Steam session only from a **lobby member** and only while it has **no Steam peer yet** (link kind != Steam). A 2nd guest's session request is logged and ignored; its channel-0 messages would be silently dropped by the game's receive loop (it releases every message whose sender != peer). [disasm]
3. The lobby is created with **type 1, max members 2** (`CreateLobby(mm, 1, 2)`). A third player cannot get into that lobby unless the limit is raised. [disasm]
4. Everything goes through **import thunks -> IAT slots**; no cached function pointers to Steam functions exist, so IAT patching (as the mod already does for the leaderboard upload) is sufficient. The callback pump uses **ManualDispatch** (the game owns the callback queue; the mod must only observe it). [disasm/exports]
5. Roles at run time are visible in game globals and in four import calls (CreateLobby = host, JoinLobby = guest), so a mod with `transport = steam` can learn its role without any command-line argument. [disasm]
6. Nothing on the Steam path can be live-tested by the developer (one account). The design below is therefore staged so that the first two rounds with a friend are observe-only / self-test and the new message code is exercised offline through a loopback back-end.

---------------------------------------------------------------------------------------------------

## 1. Lobby

### 1.1 Steam initialisation (function at RVA 0x16A8C0) [disasm: dis-steam-init-0x16A8C0.txt]
- `SteamAPI_InitFlat(errbuf 0x400)`; on success `SteamAPI_ManualDispatch_Init()`, `hpipe = GetHSteamPipe()` stored at **0x653354**, then `SteamInternal_FindOrCreateUserInterface(GetHSteamUser(), "<version>")` for each interface, stored in globals:

| global (RVA) | interface string | meaning |
|---|---|---|
| 0x653350 | (byte) | "Steam up" flag, set to 1 at the end of init |
| 0x653354 | (u32) | HSteamPipe, used for every ManualDispatch call |
| 0x653358 | `STEAMUSERSTATS_INTERFACE_VERSION013` | leaderboards |
| 0x653360 | `SteamFriends018` | ISteamFriends |
| 0x653368 | `STEAMAPPS_INTERFACE_VERSION009` | |
| 0x6534a8 | `STEAMUGC_INTERFACE_VERSION021` | workshop |
| 0x6534b0 / 0x653318 | `SteamUser023` | ISteamUser (two copies) |
| 0x6534b8 | `STEAMREMOTESTORAGE_INTERFACE_VERSION016` | |
| **0x653308** | `SteamMatchMaking009` | **ISteamMatchmaking** |
| **0x653310** | `SteamNetworkingMessages002` | **ISteamNetworkingMessages** |
| 0x653348 | (u64) | pending `CreateLobby` SteamAPICall_t (0 = none) |

  ISteamUtils comes from the flat accessor `SteamAPI_SteamUtils_v011()` at each use; ISteamNetworkingUtils from `SteamAPI_SteamNetworkingUtils_SteamAPI_v004()` once. [disasm]
- **SetGlobalConfigValueInt32** is called twice on the NetworkingUtils pointer: `(utils, 10, 0x100000)` and `(utils, 11, 0x100000)`. [disasm] The enum values 10 and 11 are, as far as I remember, `SendRateMin` / `SendRateMax` (so: min and max send rate 1 MiB/s). [recalled, unverified]
- Game-side readiness test used everywhere ("avail"): `steam_up==1 && matchmaking && messages && user != 0` (friends != 0 where the overlay is used). [disasm]

### 1.2 What triggers CreateLobby (the INVITE FRIEND button handler, RVA 0x3DD60) [disasm: dis-invite-friend-0x3DD60.txt]
Logs `INVITE FRIEND: steam <c82f8> side <ba9> lobby <c8300>, Steam lobby available <avail>, overlay on <IsOverlayEnabled>` (the line in the real log), then:
- **If `c82f8 (session.steam) != 0 && side == Host(0) && c8300 (lobby id) != 0`** and Steam is available: **`ActivateGameOverlayInviteDialog(friends, lobbyId)` again** (this is "INVITE AGAIN"). No new lobby.
- **Else**, if avail: `coop_leave()` (0x293400, which calls `LeaveLobby` at 0x293657), then **`CreateLobby(matchmaking, eLobbyType = 1, cMaxMembers = 2)`** (`mov edx,1 / mov r8d,2`, call at RVA 0x3DF52). The returned SteamAPICall_t is stored in 0x653348; session state is set to `phase = 1 (Waiting)`, `side = 0 (Host)` (word write 0x0001 to 0x6c7ba8), `c82f8 = 1` (steam flag). Then the flash `coop.flash.making_lobby` / `coop.flash.invite_no_overlay` (function 0x57240, tests `IsOverlayEnabled`).
- If Steam is not available: flash `coop.flash.no_steam` / `lobby_failed`.
- Lobby type 1 = FriendsOnly. [recalled, unverified (enum values of ELobbyType)]

Session globals (all in the 0x6c7ba8.. / 0x6c82f8.. area) [disasm]: `0x6c7ba8` phase (0 Idle,1 Waiting,2 Connected; named from the real log line "phase Waiting"), `0x6c7ba9` side (0 Host,1 Guest), `0x6c82f8` steam flag, `0x6c8300` lobby id (u64), **`0x6c8308` pending-join lobby id (u64)**, `0x6c7bb0/bb1` link kind/state, `0x6c7c58` peer SteamID64.

### 1.3 How the game learns about Steam events (callback pump, RVA 0x3A41C0..) [disasm: dis-callback-pump-0x3A41C0.txt]
Every frame: `SteamAPI_ManualDispatch_RunFrame(hpipe)`; loop `GetNextCallback(hpipe,&msg)` ... `FreeLastCallback(hpipe)`. Callback ids that produce lobby events, translated into an event queue (global 0x653320 ptr / 0x653328 len, entries of 24 bytes: `u8 kind; u64 a @+8; u64 b @+0x10`):

| callback id (hex/dec) | what the code extracts | event kind queued |
|---|---|---|
| 0x2bf (703) SteamAPICallCompleted | handle compared with 0x653348; then `GetAPICallResult(hpipe, handle, buf, 0x10, 0x201, &failed)` | result struct `{i32 eResult; u64 lobbyId}`: eResult==1 -> **Created(0)** else **Create_Failed(1)**; `a = lobbyId` |
| 0x1f8 (504) | `[+0x10]==1` -> success; lobby id = `[+0]` | success **Entered(2)** / failure **Enter_Failed(3)** (code `sete dil; xor dil,3`) |
| 0x14d (333) | copies 16 bytes `{lobby, friend}` | **Join_Requested(4)** |
| 0x1fa (506) | only if `[+0x18] & 0x1e` (left/disconnected/kicked/banned); copies 16 bytes `{lobby, user}` | **Member_Left(5)** |
| 0x4e3 (1251) | `SteamNetworkingIdentity_GetSteamID64(&cb)` | **Session_Request(6)**, `a = requester id` |
| 0x4e4 (1252) | same | **Session_Failed(7)**, `a = remote id` |

(The numeric callback ids' Steam names are from memory. [recalled, unverified] The event kinds match `steam.Lobby_Event_Kind = Created, Create_Failed, Entered, Enter_Failed, Join_Requested, Member_Left, Session_Request, Session_Failed` from typeinfo. [typeinfo])

### 1.4 Event consumer (RVA 0x3A22C0..0x3A3030; jump table at RVA 0x4E7884) [disasm: dis-lobby-event-handlers-0x3A2580.txt]
Every event is logged (`Steam event <Kind>: lobby .. user .. (session: phase .. side .. steam .. lobby .. link .. peer ..)` - the real log line), then:

| kind | behaviour |
|---|---|
| **0 Created** | If `c82f8 && side==Host && c8300==0`: `c8300 = lobby`; if avail && friends: **`ActivateGameOverlayInviteDialog(friends, lobby)`** (call at 0x3A2603). Any other state (not a steam session, not host, or a lobby already held): **`LeaveLobby(new lobby)`** (0x3A2A9B). |
| 1 Create_Failed | If steam-session host with no lobby: flash `coop.flash.lobby_failed` + `coop_leave`. |
| **2 Entered** | Only acts if `c82f8 && side==Guest && lobby==c8300 && link.kind != Steam`. `owner = GetLobbyOwner(mm, lobby)`; if owner == 0 or owner == me -> flash (lobby_failed) + coop_leave. Else: `link_close(&link)`, copy a **0xA8-byte link template (kind=3 Steam, state=2 Up)** over 0x6c7bb0, **`peer = owner`**, `phase = 2`, then the Hello builder (0x2A31B0) is called -> the guest sends its Hello (name = `GetPersonaName`) immediately. The host's own Entered for its own lobby is ignored (side != Guest). |
| 3 Enter_Failed | steam-session guest: flash `join_failed_steam` + coop_leave. |
| **4 Join_Requested** | `join_to_lobby(lobbyId)` (RVA 0x5C580, below). |
| 5 Member_Left | If `c82f8 && link.kind==Steam && user == peer`: set link error text and `link.state = Down(3)`. A leaving member that is not the peer is ignored. |
| **6 Session_Request** | If `c82f8 == 0`: log, ignore. If `link.kind==Steam && requester==peer`: **`AcceptSessionWithUser(msgs, identity(requester))`** (call 0x3A29EE). Else if **`link.kind != Steam && side==Host && c8300 != 0`**: iterate `n=GetNumLobbyMembers(mm,lobby)`, `GetLobbyMemberByIndex(mm,lobby,i)`; if the requester is a member: build identity, **`AcceptSessionWithUser`** (0x3A2F42), log, `link_close`, install the Up Steam link template, **`peer = requester`**, `phase = 2`, send Hello. Not a member: log and ignore. If `link.kind == Steam` and requester != peer: **ignored** (log). |
| 7 Session_Failed | If `c82f8 && link.kind==Steam && user==peer`: link error text, `state = Down`. |

So: **the host's guest identity comes from the first Session_Request of a lobby member** (not from LobbyChatUpdate/LobbyEnter), and **a second guest while one is connected is never accepted by the game**. The state `Down` is also what stops the game's co-op (`coop_leave` follows, which calls `LeaveLobby` at 0x293657 [disasm]) - so **if guest 1 (the peer) leaves, the host game tears down the lobby for everybody**. [inferred from the call sites; the same consequence exists on the TCP path: relay `host_s1_down` drops the extras.]

### 1.5 How a guest joins [disasm]
Two entries, both end in the same function `join_to_lobby(lobbyId, ctx)` (RVA 0x5C580):
1. **`GameLobbyJoinRequested_t` (callback 0x14d)** -> event Join_Requested -> `join_to_lobby`. (Invite accepted in the overlay / Steam chat while the game is running.)
2. **Command line `+connect_lobby <id>`**: the argv scanner at RVA 0x1B2FA..0x1B38C looks for a 14-char argument `+connect_lobby` and parses the NEXT argument as a u64 into **0x6c8308**; the per-frame code at 0x3A2332 reads it: `if (c8308 && avail) { c8308 = 0; join_to_lobby(c8308) }`. (This is what Steam's "Join Game" from the friends list passes. [recalled, unverified])
`join_to_lobby`: logs; if already `c82f8 && c8300==lobby` -> nothing; else `coop_leave()`; if avail && lobby != 0: **`JoinLobby(mm, lobby)`** (call 0x5C66A); if it returns a non-zero call handle: `phase=1, side=Guest(1)`, `c82f8=1`, `c8300=lobby`, flash `coop.flash.joining`; else flash `join_failed_steam`. The result is NOT taken from the call result of JoinLobby but from the `LobbyEnter_t` callback (0x1f8) -> event Entered.

### 1.6 >2 members
No member-count check anywhere on either side [disasm: only the member loop in Session_Request]. On the host the 3rd member is simply never accepted (see 1.4); on a guest the owner is used as peer regardless of how many members exist. The practical limit is therefore the lobby's own member limit (2, from the CreateLobby call).

---------------------------------------------------------------------------------------------------

## 2. Transport

### 2.1 Call sites of the four NetworkingMessages functions [disasm: evidence-steam-callsites.txt]

| function | call site(s) (RVA) | caller |
|---|---|---|
| `SendMessageToUser` | 0x44E98 | `link_send` (the only one) |
| `ReceiveMessagesOnChannel` | 0x50F44 | `link_pump` Steam branch (`link_pump_steam`) |
| `AcceptSessionWithUser` | 0x3A29EE, 0x3A2F42 | Session_Request handler (re-accept for the peer; first accept of a lobby member) |
| `CloseSessionWithUser` | 0x9759D | `link_close` (only when `kind==Steam` and `peer!=0`) |

### 2.2 Exact calls [disasm 0x44E40..0x44EA0, 0x50F20.., 0x97580..; decompiled 44BF0.c, 50E50.c, 97440.c]
- **Send**: `SendMessageToUser(msgs = 0x653310, identity*, data, size, flags = 0x28, channel = 0)`. The identity is built with `SteamNetworkingIdentity_Clear(&buf)` + `SetSteamID64(&buf, peer)` (buffer 0x88 bytes, copied to a second 0x88 buffer whose address is passed). Return value must be `== 1`, otherwise: link error "the connection was lost", `state = Down`. Only done when `state == Up`, `steam_up`, and all three interface pointers non-zero. flags 0x28 = 0x08 + 0x20 which are, as far as I remember, `Reliable` and `AutoRestartBrokenSession`; `NoNagle`/`NoDelay` are not set. [flags value disasm; meaning recalled, unverified]
- **Receive** (`link_pump`, only when `kind==Steam && state==Up`): loop `n = ReceiveMessagesOnChannel(msgs, channel = 0, &pMsg, maxMessages = 1)`; `n<1` ends the loop. Per message: `data = *(void**)(msg+0)`, `size = *(int*)(msg+8)`, sender = `SteamNetworkingIdentity_GetSteamID64(msg+0x10)` (offsets consistent with `SteamNetworkingMessage_t`: m_pData, m_cbSize, m_identityPeer [recalled]); the data is copied, then `SteamNetworkingMessage_t_Release(msg)`. **Accepted only if `sender == peer (0x6c7c58)` and `size < 0x100041`**; anything else is dropped silently (no log, no state change). Accepted data is appended as one `{ptr,len}` entry to the inbound list at 0x6c7bd0/bd8/be0.
- **Framing**: `link_send` on Steam passes the frame bytes (kind byte first) directly; the TCP branch writes `u32 len` + bytes into a stream buffer. The consumer (`link_recv`, inlined in 0x3A20C0, RVA 0x3A3241) pops **one inbound entry = one frame** for kinds Loopback/Steam and calls `coop_handle` with it, whereas the TCP branch parses `u32 len` (reject `len >= 0x100041`) out of the byte buffer (RVA 0x3A32F0..). [disasm: dis-link-recv-0x3A3030.txt] **So on Steam: no stream, no partial frames, no length prefix.**
- **Max message size** the game accepts: 0x100040 bytes (1 MiB + 64). Steam's own per-message send limit is, as far as I remember, 512 KiB, which is *smaller* than what the game assumes; whether any game frame (map parts, Start payload, Plan blob) reaches that is **not determined** (relay's XG_MAX_FRAME for extra guests is 256 KiB, which suggests map parts are smaller). [recalled, unverified]
- **Ordering / reliability**: the game assumes the TCP-like guarantee (lockstep: `lockstep_remote_cmd` rejects any seq gap and drops the link, protocol.md sec 4). It gets it from `Reliable` on one channel [recalled: reliable messages on one channel to one user are ordered].
- **Link state on Steam** [disasm]: `Up` is set the instant the link template is installed (guest: on Entered; host: on accepted Session_Request); there is no Waiting state for Steam. Down is set by: send failure (return != 1), Member_Left of the peer, Session_Failed of the peer, `GetNextCallback`-independent. There is **no heartbeat or timeout of its own** on the Steam link (Ping/Pong frames exist at the game level). The pump does nothing when state != Up.
- **Close**: `link_close` calls `CloseSessionWithUser(msgs, identity(peer))` when kind == Steam (before the link struct is zeroed).

### 2.3 Session acceptance (question 3) [disasm]
- Callback-driven only (Session_Request event), never proactive. Accepts (a) a repeat request from the current peer, (b) when it has no Steam peer yet and the game is the lobby owner (Host): the first requester that is in `GetLobbyMemberByIndex` of its lobby. Never for non-members, never for a second guest.
- Unexpected sender: if the session was **not accepted**, the game never sees the messages (no accept -> Steam does not deliver them [recalled, unverified]); if the session was accepted by someone else (e.g. the mod) and its messages arrive on channel 0, the game's receive loop **releases them without looking** (silent loss). The game polls **channel 0 only**; other channel numbers are invisible to it. [disasm + recalled]

### 2.4 What the first message does (unknown that matters)
The guest sends its Hello immediately after Entered; the host first learns about the guest from the Session_Request that this triggers and accepts then. For the unmodified game to work, that first message must be delivered after the accept (or be re-sent). Whether Steam holds the first message until the accept is **not determined here**. [recalled, unverified; the game's working flow implies it, nothing in the binary proves it]

---------------------------------------------------------------------------------------------------

## 3. Hook surface (question 4)

**Sufficient.** The exe imports 83 functions from `steam_api64.dll` through the usual thunk pattern: `call thunk` -> `jmp qword ptr [IAT slot]`. A scan of `.text` for any other reference to the slots (`call/jmp [rip+x]`, `mov/lea reg,[rip+x]`) found **only the thunks** (RVAs 0x4DD918..0x4DDB04, 6 bytes apart) [disasm]. So no Steam *function* is reached through a cached pointer; only interface *objects* are cached (table in 1.1). The mod's existing `iat_slot()/iat_patch()` works unchanged (same dll name `steam_api64.dll`).

IAT slots (RVA of the 8-byte slot, full list in `evidence-exe-steam-iat-slots.txt`) relevant here:

| import | slot RVA | call sites (RVA) |
|---|---|---|
| `SteamAPI_ISteamNetworkingMessages_SendMessageToUser` | 0x634928 | 0x44E98 |
| `..._ReceiveMessagesOnChannel` | 0x634930 | 0x50F44 |
| `..._AcceptSessionWithUser` | 0x634938 | 0x3A29EE, 0x3A2F42 |
| `..._CloseSessionWithUser` | 0x634940 | 0x9759D |
| `SteamAPI_ISteamMatchmaking_CreateLobby` | 0x634780 | 0x3DF52 |
| `..._JoinLobby` | 0x634788 | 0x5C66A |
| `..._LeaveLobby` | 0x634790 | 0x293657, 0x3A2A9B |
| `..._GetNumLobbyMembers` / `GetLobbyMemberByIndex` / `GetLobbyOwner` | 0x634798 / 0x6347A0 / 0x6347A8 | 0x3A2B08 / 0x3A2B2D / 0x3A2697 |
| `SteamAPI_ISteamFriends_ActivateGameOverlayInviteDialog` | 0x634760 | 0x3DEC9, 0x3A2603 |
| `SteamAPI_ISteamFriends_GetPersonaName` / `GetFriendPersonaName` / `RequestUserInformation` | 0x634740 / 0x634748 / 0x634768 | 0x2A334F / 0x16273E / 0x3A48F3 |
| `SteamAPI_ISteamUser_GetSteamID` | 0x634738 | 0x168EA3, 0x168EF8, 0x1A7224, 0x3A2C04, 0x3A2CC0 |
| `SteamAPI_ISteamUtils_IsOverlayEnabled` / `SteamAPI_SteamUtils_v011` | 0x634778 / 0x634770 | 0x3DDAC, 0x57260 / 0x3DD9F, 0x57253 |
| `SteamAPI_ISteamNetworkingUtils_SetGlobalConfigValueInt32` | 0x634950 | 0x16AB19, 0x16AB2C |
| `SteamAPI_SteamNetworkingIdentity_Clear/SetSteamID64/GetSteamID64`, `SteamAPI_SteamNetworkingMessage_t_Release` | 0x634958/60/68/70 | 0x44E4F.. / 0x50F91, 0x50F9C |
| **`SteamAPI_ManualDispatch_RunFrame` / `GetNextCallback` / `FreeLastCallback` / `GetAPICallResult`** | 0x6349B0 / 0x6349B8 / 0x6349C0 / 0x6349C8 | pump at 0x3A41D7..0x3A5xxx |

Caveats:
- The calling convention is the flat C API (Win64); the hook receives the interface pointer as first argument (the game's own globals). A hooked function should always call through to the original for anything it does not handle.
- **ManualDispatch**: the game owns RunFrame/GetNextCallback/FreeLastCallback. The mod must not call them itself (it would steal callbacks of the game: leaderboards, workshop, lobby). To *see* callbacks, hook `GetNextCallback` (slot 0x6349B8): call the original, and when it returns true peek at `msg->m_iCallback` / `m_pubParam` (and `GetAPICallResult` for call results only with a handle the mod owns). `SteamAPI_RegisterCallback` would not fire in manual-dispatch mode [recalled, unverified]; do not use it.
- Thread: the game calls all of these on its main thread. The NetworkingMessages interface is documented as thread-safe [recalled, unverified]; the mod's own sends from a worker thread should still be minimised (see design).

---------------------------------------------------------------------------------------------------

## 4. What the mod can call itself (question 5) [exports: evidence-steam_api64-exports-relevant.txt]

Present in THIS dll (steam_api64.dll, 319128 bytes):
- **Accessors / interface creation**: `SteamInternal_FindOrCreateUserInterface`, `SteamAPI_GetHSteamPipe/GetHSteamUser`, `SteamAPI_SteamMatchmaking_v009`, `SteamAPI_SteamNetworkingMessages_SteamAPI_v002`, `SteamAPI_SteamNetworkingUtils_SteamAPI_v004`, `SteamAPI_SteamFriends_v018`, `SteamAPI_SteamUser_v023`, `SteamAPI_SteamUtils_v011`, `SteamAPI_SteamNetworkingSockets_SteamAPI_v013`. (These are exactly the versions the game requests: `SteamMatchMaking009`, `SteamNetworkingMessages002`, `SteamFriends018`, `SteamUser023`.) **The simplest source of pointers is the game's own globals** (table 1.1) read at `base+0x653308/310/318/360` and the pipe at `base+0x653354`; cross-check with a `SteamInternal_FindOrCreateUserInterface(GetHSteamUser(), "SteamMatchMaking009")` call.
- **Matchmaking**: `CreateLobby, JoinLobby, LeaveLobby, GetLobbyOwner, GetNumLobbyMembers, GetLobbyMemberByIndex, GetLobbyMemberLimit, SetLobbyMemberLimit, SetLobbyData, GetLobbyData, DeleteLobbyData, GetLobbyDataCount, GetLobbyDataByIndex, SetLobbyMemberData, GetLobbyMemberData, SetLobbyJoinable, SetLobbyType, SetLobbyOwner, InviteUserToLobby, SendLobbyChatMsg, GetLobbyChatEntry, RequestLobbyData, RequestLobbyList, + filters`. All the ones in the task list exist.
- **NetworkingMessages**: `SendMessageToUser, ReceiveMessagesOnChannel, AcceptSessionWithUser, CloseSessionWithUser, CloseChannelWithUser, GetSessionConnectionInfo`. **NetworkingUtils**: `AllocateMessage` (needed to inject messages into the game's receive path), `SetGlobalConfigValue{Int32,Float,String,Ptr}`, `SetGlobalCallback_MessagesSessionRequest/SessionFailed` (callback-by-function-pointer; interplay with ManualDispatch untested), `InitRelayNetworkAccess`, `GetRelayNetworkStatus`. Helpers: `SteamNetworkingIdentity_Clear/SetSteamID64/GetSteamID64/IsEqualTo/ToString`, `SteamNetworkingMessage_t_Release`.
- **Also present** (alternative transport): `ISteamNetworkingSockets_ConnectP2P / CreateListenSocketP2P / AcceptConnection / CreatePollGroup / ReceiveMessagesOnConnection / SendMessageToConnection / SendMessages` and the older `ISteamNetworking_*` P2P calls.
- **Friends / user**: `ISteamFriends_GetPersonaName, GetFriendPersonaName, RequestUserInformation, GetPlayerNickname, InviteUserToGame, ActivateGameOverlayInviteDialog`, `ISteamUser_GetSteamID`.
- **Callback machinery**: `SteamAPI_ManualDispatch_*` (4 functions + Init), `SteamAPI_RunCallbacks`, `SteamAPI_RegisterCallback/RegisterCallResult/Unregister*` (not usable in manual-dispatch mode, see section 3).
- **Not imported by the exe, so unused by the game, but exported**: all of the above beyond the 83 imports; calling them from the mod works because the DLL is already loaded and initialised by the game.

## 5. Names (question 6)
The game does **not** use persona names of the partner from Steam: the partner's displayed name comes from the **Hello frame** (`name` field), which the sender fills from its own `GetPersonaName` (function 0x2A31B0, `GetPersonaName` call at 0x2A334F; fallback names `coop.name.host/guest`). [disasm + protocol.md] `GetFriendPersonaName` is called at 0x16273E (outside co-op; with `RequestUserInformation(.., true)` at 0x3A48F3, i.e. leaderboard names). Consequence: the mod's existing roster (names from Hello, relayed by the host) already yields real Steam names for every guest on the Steam path, with no extra API. `GetFriendPersonaName(lobby member)` would work for friends; for non-friends it needs the user info to be fetched first. [recalled, unverified]

---------------------------------------------------------------------------------------------------

## 6. Design: the mod's N-player session over Steam

Two candidate architectures. **A** is the one asked for (ride the game's own Steam lobby/transport). **C** ("Steam as a socket provider") is the fallback I would switch to if Stage 0 shows A's assumptions are wrong. I recommend building A's lobby/observe parts first because they are shared.

### 6.1 Design A - native lobby + native first-guest path + host-side demux

**Lobby / membership**
- Host's game creates the lobby when the user presses INVITE FRIEND (unchanged). The mod hooks `CreateLobby` (slot 0x634780) and **changes `cMaxMembers` 2 -> 1 + max_guests** (new setting `steam_guests`, default **1 = argument not touched**, so a 2-player Steam session stays byte-identical). Alternative: leave CreateLobby alone and call `SetLobbyMemberLimit(mm, lobby, n)` from the `ActivateGameOverlayInviteDialog(friends, lobby)` hook, which hands the mod the lobby id at the right moment. [exports]; semantics of SetLobbyMemberLimit (owner only, effective immediately) [recalled, unverified].
- Additional guests are invited with the game's own INVITE FRIEND / "INVITE AGAIN" button (re-opens the overlay for the existing lobby, 1.2) or Steam's "Invite to game". Guests accept as in 1.5; **their games run the unmodified game code path** (JoinLobby -> Entered -> link Up to the owner -> Hello). No steering, no ports, no preamble.
- The lobby stays FriendsOnly (type 1). The mod can additionally `SetLobbyJoinable(false)` after READY/start.

**Who is "guest 1"**: whoever the game itself accepts (first lobby-member Session_Request while the game has no Steam peer). The mod reads it from `base+0x6c7c58` (or sees the `AcceptSessionWithUser` call args through the hook). All other lobby members are mod-handled extra guests (g >= 2) - the same split as TCP (S1 = game link, others = DLL links). Host + 1 guest: nothing else is touched.

**Extra guests' sessions**: the host mod observes Session_Request via the `GetNextCallback` hook (it does not consume anything). For a requester that is (a) a lobby member and (b) not the game's peer and (c) has passed the mod handshake (below), the mod calls `AcceptSessionWithUser` itself - **only once the game's link is Up with a different peer** (otherwise the game decides who is guest 1; park the request and retry per frame). The game's own handler logs "ignored" for them (1.4); harmless.

**Transport mapping**
| traffic | path |
|---|---|
| game <-> guest 1 | native: game's Send/Receive on ch 0. Host mod hooks Send/Receive: pass-through, and *observes* (feeds `relay_feed_host_out` / `relay_feed_g1_in` with `len+frame` synthesised) |
| game frames of extra guests g>=2 -> host | the guest's game sends on ch 0 exactly like guest 1. Host hook of `ReceiveMessagesOnChannel(ch 0)`: loop the real call (max 1 like the game); **if sender != guest-1 peer: copy into `relay_feed_gx_in(g, ...)`, Release, continue**; if sender == peer return it to the game. (Replaces `x_worker` and the XConn sockets) |
| host -> extra guest g | `r_emit(g)` -> mod's own `SendMessageToUser(identity(g), frame, flags 0x28, **ch 0**)` so that the guest's *game* receives it exactly as if the host game sent it (sender = host = its peer). Private kinds (0xF5/F7/F8, cursors) ride the same channel-0 stream as today (they are stripped by the guest mod) |
| host -> guest 1 when ENGAGED | the game's `SendMessageToUser` is hooked: frame -> `relay_feed_host_out`; the rewritten frames go out through the mod's real `SendMessageToUser(guest1, ..., 0x28, 0)`; hook returns 1 to the game |
| guest-1 -> host game when ENGAGED | the hook returns **mod-allocated messages** (`ISteamNetworkingUtils::AllocateMessage(size)`, set `m_identityPeer` via `SetSteamID64` = guest 1, as the game compares it with peer) built from the merged `rxq`; the game releases them with `SteamNetworkingMessage_t_Release` [recalled: AllocateMessage'd messages release through their own function pointer] |
| mod control channel (slot assignment, mode negotiation, roster, pool hashes, cursors/pings) | **channel 7** (any value != 0): the game never polls it. Host mod polls `ReceiveMessagesOnChannel(7)` from its existing control thread (or from the game-thread hook once per frame), guests send with `SendMessageToUser(host, ch 7)`. Frames keep today's format (`session.h`, one frame per message, no length prefix, cap 4 KiB). Cross-channel ordering is not assumed (as today: control and data are different TCP connections) |
| guest side private-frame stripping (GRx) | guest mod hooks `ReceiveMessagesOnChannel(ch 0)`: feed each message into `grx_feed` (with a synthesised 4-byte length), then return the frames GRx queues as messages (modify in place if same size / drop if stripped / `AllocateMessage` otherwise) |

**What can be reused as-is** (frame-level, no Winsock): `session.h` entirely (it already passes frames *without* length prefix to `ctl_send` and parses frames); `relay.h` Relay logic (`r_*_frame`, emit sinks); `plan3.h`, `pool3.h`, `cursors.h`, `bar7.h`; `modcore.h` config. **What needs a transport abstraction** (the only places that assume a byte stream or a TCP socket):
1. `FrameAsm` use in `relay_feed_host_out / relay_feed_g1_in / relay_feed_gx_in / grx_feed` - feed `len||frame` synthesised from each message (4 bytes added, kept correct by construction), or add `*_frame()` entry points that skip the assembler (then no desync possible on the Steam path; the "bad stream" latches disappear).
2. `HostIO` (hio_recv/hio_send) emulates a **byte stream with partial reads/writes and WSAEWOULDBLOCK**. For Steam write `hio_msg_recv(H) -> next whole frame for the game / none` and `hio_msg_send(H, frame)`; the `rxq/txq` byte queues become frame queues; `hio_flush_tx` becomes `SendMessageToUser` per frame with "retry next frame" on a non-OK result.
3. `GRx` "pause after Start until the next recv" and "deferred Menu_Off released once preceding bytes were handed over in EARLIER recv calls" (`grx_take`, `grx_pop_action`): these count **recv calls**. On Steam the equivalent unit is a `ReceiveMessagesOnChannel` call; since the game calls it in a loop until it returns <1, the semantics differ (a TCP recv gets <=16 KB chunks; here one call = one frame). These two semantics must be re-derived and unit-tested, not assumed.
4. `zarhook.c`: S1 socket identification (`host_s1_up/down`, `h_accept/h_connect/h_bind/h_listen` bookkeeping), `steer_connect`, `send_preamble`, `listen_on`, the three TCP threads (`x_worker`, `ctl_host_thread`, `ctl_guest_thread`) - replaced by Steam equivalents: S1 up/down = peer appears/disappears in `0x6c7c58` + link state; the control threads become message loops.
5. `session.h`'s `data link + control link` pairing by nonce, `K_X_JOIN` preamble, `K_P3_SLOT`, `sess_pick_link`, `G1_WAIT_MS`: **obsolete** on Steam (identity is the Steam ID, the game decides guest 1). Keep the index assignment (`K_P3_ASSIGN`), mode, roster, hash, cursor frames.

**Role at run time** (today: `zar.ini role = host/guest`, mod supplies `--coop-host/--coop-join`)
- New setting `transport = tcp (default) | steam`. With `transport = steam` and `role = auto` the mod installs the IAT patches at start (data-only writes, same technique as the leaderboard guard; can be done in `early_init` under the loader lock, or in the init thread before `g_hooks_ev` is set, as for the command line) and **supplies no coop arguments**.
- Role is learned from the game: `CreateLobby` hook fires -> **host** (also `0x6c7ba9 == 0 && 0x6c82f8 != 0`); `JoinLobby(lobby)` hook fires -> **guest** of that lobby; `LeaveLobby`/`CloseSessionWithUser`/link Down -> back to idle. The peer list comes from `GetLobbyMemberByIndex` (exports) and the callbacks; the host's identity on a guest = `GetLobbyOwner` = `0x6c7c58`.
- **Consequence for "role = off -> no hooks at all"**: unchanged and absolute for `role = off`. `transport = steam` is an explicit opt-in under which the Steam slots are patched in **passthrough** from the start (they must exist before the game's first call; patching lazily after a poll is possible but racy). Passthrough means: same arguments, same return values, nothing parsed. State this in the README next to the existing sentence.
- The guest must also know "am I guest 1 or extra" only for logs: the host's `K_P3_ASSIGN` over ch 7 provides it; the game traffic path is identical for both.

**Plain host + 1 guest stays untouched?** Yes, if (i) `steam_guests` defaults to 1 (no CreateLobby edit), (ii) the Receive hook returns the game's messages unmodified and only diverts messages **from non-peer senders** (which the game would drop anyway), (iii) no session is accepted by the mod unless an extra guest has completed the ch-7 handshake, and (iv) relay ENGAGE conditions are the existing ones (a battle started with an extra guest joined).

### 6.2 Security
- Steam authenticates the sender identity of NetworkingMessages [recalled, unverified]; lobby membership (FriendsOnly lobby, joined by invite / lobby id) replaces the "door lock". Keep the optional `key` in the ch-7 hello (defence in depth, wrong-build detection): costs nothing, and the key is then not sent in clear over the internet but over Steam's encrypted link [recalled, unverified].
- Untrusted input the mod parses, and from whom: (1) ch-0 frames from **extra guests** (lobby members that passed the handshake) via `relay_feed_gx_in` - already capped (XG_MAX_FRAME 256 KiB), strict, latched `reject`; here additionally check the Steam message size **before** copying; (2) ch-7 frames from guests (`sess_ctl_frame`, CTL_MAX_FRAME 4 KiB, exact-length parsers); (3) ch-0 frames from guest 1 are parsed by the **game** exactly as today (and observed by the mod); (4) host -> guest: private kinds parsed by GRx (unchanged). New rule: ch-0/ch-7 messages from senders that are **not** lobby members or not yet through the handshake are released unread (never queued). Never call `AcceptSessionWithUser` for a non-member (what the game itself does).
- Pre-existing exposure removed: no listening TCP ports at all on the Steam path (3 listeners today).

### 6.3 What this design does **not** solve / known limits
- If guest 1 (the game's peer) leaves, the host game ends the lobby (1.4): all guests are dropped. Same as today's S1 drop; fixing it would need the mod to keep a stub peer alive - out of scope.
- Guests must have the mod for extra-guest functionality; an unmodded friend joining as guest >= 2 is ignored by the game and by the mod (never accepted) - he sits in the lobby doing nothing.
- Steam relay latency (SDR) is added to every lockstep input-delay estimate: the game adapts its input delay from RTT (`c68`, protocol.md) but extra guests' RTT is only seen through the relay; untested.

### 6.4 Design C - Steam as a socket provider (fallback / alternative)
Leave the game on its TCP path (`--coop-host/--coop-join` supplied by the mod as today) and carry **byte streams over Steam messages on mod-owned channels (>= 1)** between mods: guest mod runs a local TCP listener (127.0.0.1:P, the game's `--coop-join` target is rewritten to it with the existing `steer_connect` machinery), chops the stream into <= 64 KiB messages (`SendMessageToUser` ch 1 = "game stream", ch 7 = control), host mod reassembles and either connects to the game's local listener (guest 1) or feeds the existing XConn path (extras). Discovery without a lobby: the guest's `zar.ini` names the host's **SteamID64**; the host mod accepts sessions from an allow-list / roster.
- Pros: **everything above the byte stream is today's tested code**, identical for all guests; no AllocateMessage injection; no assumptions about the game's Steam handling (guest 1 leaving, accept logic, flags); no 512 KiB-vs-1 MiB question (stream is chunked). Steam-specific code is ~300 lines (send/receive/accept/close on channels >= 1, identity, backpressure) and fully loopback-testable.
- Cons: no in-game INVITE FRIEND / Join Game UX (needs SteamID64 in config; or the mod observes the game's lobby just to learn Steam IDs, which needs part of A anyway); every guest including guest 1 must run the mod; the game's own Steam co-op UI is bypassed.
- Decision rule: do Stage 0 and 1 below (shared by both). If Stage 0 shows the game's Steam flow differs from sections 1-2 (e.g. first message is lost before accept, or accept by the mod redirects guest 1's messages), switch to C.

---------------------------------------------------------------------------------------------------

## 7. Stages, effort, what each proves (coding effort in working days for someone who already knows the code base; "blind round" = one build handed to the user and a friend, turnaround typically 1-3 days each)

| stage | content | effort | what it proves / needs |
|---|---|---|---|
| **0 Observe-only** (`transport = steam-observe`) | IAT-patch the slots in section 3 in pure passthrough + `GetNextCallback` peek; log, with decoded args and return values: Create/Join/LeaveLobby (type, max members, ids), invite dialog, every callback id + first 64 bytes, Send/Receive/Accept/Close (peer id via `GetSteamID64`, channel, flags, size, return, first bytes, timestamps), `GetNumLobbyMembers`/member list on events, game globals (0x6c7ba8/a9, bb0/bb1, c58, c82f8, c8300) once per second, max/size histogram of frames, Seal/Ping interval. User + 1 friend play a normal 2-player Steam co-op incl. a map transfer and a battle, then post the log. | 1-2 | **blind round 1.** Settles: flags/channel/size really as in section 2, whether the first guest message arrives (accept ordering), callback ids/struct layout (1.3), whether the host sees LobbyEnter for its own lobby, order of Entered vs Session_Request, frame sizes (>512 KiB?), RTT. Zero gameplay risk (passthrough; wrap all hook bodies in `__try`, bypass on exception like `g_hio_fault`). |
| **1 Transport abstraction + loopback back-end (no Steam)** | `Transport` interface (send_frame(peer,ch,bytes), poll(ch)->(peer,bytes), accept(peer), close(peer), alloc_msg) with back-ends: (a) in-memory simulator (N identities, ordered/reliable per channel, optional reordering ACROSS channels, drops of unaccepted sessions, size limit 512 KiB, session-request callbacks, message objects with m_pData/m_cbSize/m_identityPeer/release), (b) real loopback TCP so several game instances on one PC use it. Re-point relay/session/GRx to frame entry points; keep the byte-stream (TCP) transport as another back-end. Port the existing unit tests (`tests_n/s10/...inc`) to run over the simulator, and add tests for the three recv-call-semantics items in 6.1(3). | 5-8 | Proves the message-granular relay/GRx/session logic and regression-safety of the TCP path, offline. Can run on the dev PC with the existing harness. |
| **2 Steam emulator rig (optional but I recommend it)** | A `transport = steam-emu` mode that hooks the game's Steam imports and **implements** InitFlat/ManualDispatch/CreateLobby/JoinLobby/lobby members/NetworkingMessages/AllocateMessage/GetSteamID/GetPersonaName on top of a localhost message bus (one coordinator process or named pipes), fabricating the callbacks of 1.3. Several game instances on the dev PC then run the **game's own Steam co-op code** (c82f8 session, Hello, link kind 3, event handlers) against N "friends". | 6-10 | Proves the injection of mod-allocated messages, the host demux, role detection from CreateLobby/JoinLobby, guest-1-leaves behaviour, ENGAGED/passthrough switching on the real game code path. Cannot prove Steam semantics (those come from Stage 0 logs). Largest single cost; skippable if Stage 3 rounds are cheap. |
| **3 Control channel + role detection + demux (A)** | ch-7 control over Steam (hello, assign, mode, roster, hash, cursors), role detection hooks, CreateLobby limit patch, extra-guest session accept after handshake, ch-0 demux, host->guest k sends, guest-side GRx on messages. Exhaustive per-message logging (debug=1 style) from day one. | 6-9 | **blind rounds 2-3**: round 2 = host + 1 guest (must behave exactly like Stage 0 / unmodded) and host + 2 guests (planning only); round 3 = full battle with 3-4 players. |
| 4 Hardening | reconnect / guest-leaves handling, size > 512 KiB frames, lobby joinable lock, README + `transport` docs, packaging | 2-4 | final blind round |

Rough total: **~20-30 working days of coding, plus 3-5 blind rounds** (so several calendar weeks). Design C: Stage 0 and 1 identical; instead of Stages 2-3 about 6-9 days (stream bridge, channel framing, backpressure, SteamID allow-list) and 2-3 blind rounds.

**Reducing blind rounds** (developer has one account, one PC):
1. Stage 0 is logging-only; its log answers every "[recalled, unverified]" item above that is observable from the game's own behaviour, before any behaviour is changed.
2. Everything message-shaped runs offline over the Stage 1 simulator, which must model the Steam rules we *believe* in (unaccepted sessions drop messages, cross-channel reordering, 512 KiB limit, release semantics). Each wrong belief found by a blind round becomes a new simulator rule + regression test, so a failure is never debugged twice.
3. A **mod-only self-test** (no game co-op needed) for the first friend round: `steam_selftest = <friend's SteamID64>` makes both mods send N numbered messages on channels 7/8 (sizes 100 B / 64 KiB / 512 KiB / 1 MiB), accept sessions, echo, and log RTT, loss, ordering, errors per size. Tells within one 5-minute round whether a mod-owned channel works through the friends' NATs, what the size limit is, and what `SendMessageToUser` returns on overflow.
4. Every Steam call in the mod is logged with arguments and return values, **once per call** until a count threshold, then sampled, plus a one-line state summary every second - the same style as the existing `RELAY:`/`SLOT:` lines. A feature flag per risky behaviour (`steam_guests`, `steam_inject`, `steam_ch0_demux`) so a round can fall back by editing zar.ini instead of shipping a new build.
5. Ship Stage 3 behind `steam_guests = 1` default: a friend who just wants the 2-player Steam co-op is not exposed to the new code (see 6.1 untouched property).

**Unknowns that only a live test can settle**
1. Does Steam deliver a user's first message after `AcceptSessionWithUser`, and does the first-message callback arrive for lobby members that already share a lobby? (2.4)
2. Is `AcceptSessionWithUser` by the mod for a user the game ignores harmless (no effect on the game's peer)? Can a user's messages reach the game's channel-0 queue before the mod demuxes them (race with the game's own poll)? (I assume the hook loop runs first because it IS the game's poll.)
3. Maximum message size / return codes (the game assumes 1 MiB, I believe Steam allows 512 KiB). (2.2)
4. Does `SetLobbyMemberLimit` / `CreateLobby(...,8)` behave as expected for FriendsOnly lobbies; does the host get `LobbyChatUpdate` (Entered) for each member; ordering of `GetLobbyMemberByIndex`.
5. Can a mod-allocated `SteamNetworkingMessage_t` (AllocateMessage) be released by the game's `SteamNetworkingMessage_t_Release` import without issue, with `m_identityPeer` set only via `SetSteamID64`?
6. Relay/P2P connect time and RTT with 4+ players; effect on the game's adaptive input delay (c68, 6..90 ticks).
7. What the host game does when a non-peer lobby member leaves/joins at odd moments (Member_Left is ignored unless it is the peer; no other effect expected).
8. Whether the `+connect_lobby` path works with the mod's `GetCommandLine` patch (the mod appends args only when `--coop-*` is absent; in steam mode it supplies none).

---------------------------------------------------------------------------------------------------

## 8. Comparison: collapse the three TCP ports into one (still TCP)

**What it is.** The mod listens on one public port (say 27015). It starts the game's own listener on a private loopback port by supplying `--coop-host <p2>` (the mod already supplies the arguments) and relies on the existing `bind` hook to keep it on 127.0.0.1. Every incoming connection sends a first frame that says what it is: `K_P3_HELLO` (control), `K_X_JOIN` (extra guest data), or a normal game frame (guest 1 data - or a mod preamble naming the role). The mod then (a) bridges guest 1's connection to the game's loopback listener (a plain byte pipe; the existing S1 hooks work unchanged because the game's S1 is a real socket from 127.0.0.1), (b) hands extra-guest data connections to the existing XConn code, (c) hands control connections to the existing session code. The mod's guest side connects all three to the same host:port.

**Effort**: ~1.5-3 days (listener multiplexer, loopback bridge with back-pressure for guest 1, first-frame classifier with the existing 5 s preamble timeout, tests) - and it is **fully testable on the dev PC** (no Steam). Risk: low; touches only connection setup.

**Solves**: three port forwards -> one; lowers exposure (the game's own port is no longer reachable from outside; only the mod's parser faces the network); simplifies firewall/virtual-LAN instructions; makes UPnP/NAT-PMP auto-mapping (a further optional step, ~2 days, works only on routers that allow it) a single mapping.
**Does not solve**: the host still must be reachable from the internet (port forward, UPnP, or a virtual LAN), CGNAT/double NAT, dynamic IP, sharing the address, the shared key still travels in clear text over the internet, and no friend-list/invite UX.

**Verdict**: worth doing as an independent quick win (it also becomes the TCP back-end of the Stage 1 transport abstraction), but it is not an answer to "nobody forwards ports"; only the Steam transport is.

---------------------------------------------------------------------------------------------------

## 9. What I could not determine, and why
- Steam's own behaviour (session accept ordering, message size limit, flag meanings, ELobbyType values, callback id names, AllocateMessage release semantics, thread safety, manual-dispatch + registered callbacks): no Steam headers or docs were used (rule: not from memory); the DLL only gives export names. Everything marked [recalled, unverified] is open until Stage 0.
- Frame sizes the game actually sends (can any exceed 512 KiB: Start payload, Plan blob, map parts): needs reading `coop_mapsend`/`coop_plan_blob` size logic or the Stage 0 histogram; not done.
- Exact text of the `Member_Left`/`Session_Failed` flash messages and the guest/host difference when `coop_leave` runs after Down (function 0x293400 is 2294 bytes; only its `LeaveLobby` call at 0x293657 was identified).
- The precise `ba8` phase enum names beyond the log line "phase Waiting" (value 1); `0x6c7ba8 = 2` after link up is from the disassembly.
- Behaviour of `ActivateGameOverlayInviteDialog` when a lobby with more than 2 slots exists (overlay UI is Steam's).
- Whether the per-frame function pumps `link_pump` in every game phase (it is gated on `phase != 0`, `0x6c7ba8`, at RVA 0x3A3039); I did not check phases in which a guest is in the lobby but the host game is on another screen (messages queue in Steam until the next poll).
