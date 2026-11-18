# Cursors, name plates and pings - what the game does and how stage 10 reuses it

Tags: **[decompiled]** = read in Ghidra decompiler output (`stage2\ghidra\decomp\2B3960.c`, `stage10\analysis\decomp\{589E0,362CD0,36ECA0}.c`);
**[disasm]** = read in a disassembly slice (`stage10\analysis\out\dis_*.txt`; the 78 KB frame function 0x3A20C0 was never decompiled); **[inferred]** = deduction;
**[observed]** = seen in a live run of the game copy. RVAs relative to the image base; `.bss` globals (0x653000..) are plain globals. No `coop_cursor*` names exist in
`stage1\all_locations.csv` (the cursor code is in the unnamed procedures below; the config comment calls the file `coop_cursor.odin`).

## 1. Messages and how the receiver stores them

| message | body (after the u32 length; byte 0 = kind) | stored at |
|---|---|---|
| Cursor (19) | `[19] u8 visible @1 | f32 x @2 | f32 y @6`, any length >= 10, accepted only if `abs(x) < 1e7 && abs(y) < 1e7` (float at rva 0x60eda0, bit mask 0x60bcb0) | `coop_handle` case 0x13 **[decompiled]**: visible byte `0x655020` (`!= 0`), x `0x655024`, y `0x655028` |
| Mark (20) | `[20] f32 x @1 | f32 y @5`, length >= 9, same range test | `coop_handle` case 0x14 **[decompiled]**: appended to the ping list (below) |

* Coordinates are **world** coordinates: the draw code projects them with `FUN_140072980(packed x|y, &screen)` which returns a bool (on-map) **[decompiled]**. No side/owner field, no
  timestamp, no sequence number. The only "who" is that the receiver has exactly one partner.
* Cursor handler has no game-state condition. The Mark handler requires `0x6c7ba8 == 2`, `0x6c7d18 != 0` (partner joined), `qword 0x6b6ff0 == 2`, `qword 0x6bdf88 == 0`,
  `0x6c82e9 == 0` **[decompiled]** (`0x6b6ff0` is a game-mode value written/read in ~120 places; 2 = the map view with co-op active **[inferred]**).
* The remote cursor is ONE state (visible, x, y). It has **no timeout**: it stays until the sender sends visible = 0, until the co-op reset block (`coop_handle` 0x2B613B zeroes
  0x655020..0x6550c0) or until the per-frame code writes 0 to `0x655020` because the link is not Up (`0x3A69BC`) **[decompiled/disasm]**. A still cursor sends nothing.
* Ping list **[decompiled/disasm]**: base `0x65503c`, 8 entries x 16 bytes `{f32 x, f32 y, f32 age, u8 flag, 3 pad}`, count (i64) at `0x6550c0`. Shared by both sides, **not**
  per side. The Mark handler writes flag = `(my side byte 0x6c7ba9 != 0)` = "the partner is the host"; the local ping (`FUN_1400589e0`, called on a right-click that does nothing
  else: world position from `FUN_1401a4020`) writes flag = `(my side == 0)` = "I am the host" and sends the Mark. Colour is chosen from that flag at draw time. When the list is full the
  entry with the largest age is replaced by the last entry, then the new ping is appended. The per-frame code (`0x3A36F2..0x3A378A`) adds dt to each age and removes an entry when
  `age >= max(ping_seconds, 0.1)`.
* Sender of Cursor (frame function, `0x3A38A5..0x3A3A0B`, message built near `0x3A7B4F`, not read) **[disasm]**: in the map mode it compares the cursor's visibility with the last sent
  value (`0x65502c`), throttles by `1/cursor_send_hz` (float `0x6afcb0`, timer `0x655038`) and by a squared-distance threshold, remembers the last sent position (`0x655030/34`).
  Visible -> hidden is sent once (visible = 0). So the game sends nothing while the mouse is still and Cursor frames only exist while a real mouse moves **[observed: no Cursor frames in
  idle loopback sessions]**.

## 2. Draw path (answers: no separate draw routine exists)

Both drawing blocks are **inlined** in huge functions; there is no function boundary to hook and no Odin-context call to make **[decompiled]**:

* **Block A, rva `0x364153 .. 0x364523`, inside `FUN_140362cd0`** (289 KB decompile; called from the frame function at `0x3B4E88`): `if (visible)` -> `FUN_140072980(world xy)` ->
  on-screen test against the viewport -> colour -> two loops of `FUN_14035c070(x0,y0,x1,y1)` (a rect fill with the colour u32 at `[rsp+0x20]` and the command list `RSI` at `[rsp+0x28]`):
  a dark disc (radius 7, colour `0xe60f0d0d`) and a coloured disc (radius 5) = **the dot**; then the name is measured (`FUN_1400d36b0` / `FUN_140142930` on the string copied from
  `0x6c7d20`) and one more `FUN_14035c070` draws a coloured bar = **underline** **[decompiled]**. After the block (`0x364523`) the same function draws the pings.
* **Block B, rva `0x36F2BC .. 0x36F557`, inside `FUN_14036eca0`** (called from `FUN_140362cd0` at `0x36884D`): gated by `0x6c7ba8 == 2`, `0x6c7d18`, `0x6b6ff0 == 2`, `0x6bdf88 == 0`,
  `0x6c82e9 == 0`, visible; projects the same world point, checks it is inside the window, measures the name and draws the **name plate**: box colour fixed `0xff120e0c`
  (`FUN_1404c1160/1404c1370`) and the text `FUN_1401a0a80` with the string from `0x6c7d20/28` **[decompiled]**. (That B is the text layer is **[inferred]**.)
* **Colour source** **[decompiled/disasm]**: config cells (floats 0..1, loaded from config.ini `[coop]`): host colour RGBA at `0x6afc88`, guest colour RGBA at `0x6afc98`;
  `ping_seconds` `0x6afca8`, `ping_radius` `0x6afcac`, `cursor_send_hz` `0x6afcb0`. Which cell the dot uses is selected by MY side byte `0x6c7ba9`: a guest draws the host's colour, a
  host draws the guest's. The label text comes from the partner-name global (`0x6c7d20` ptr, `0x6c7d28` len, set in the Hello handler).
* **Own cursor / pings:** the local mouse cursor is the OS cursor; neither block draws it. A player's OWN pings are inserted into the same ping list by `FUN_1400589e0` and drawn by the
  same ping code (colour from the flag = "I am host").

Consequence: reuse is possible only by **re-running the inlined code** with a different state. That is what stage 10 does (section 3). Calling the draw "function" is impossible; a separate
renderer was not built (not allowed this round).

## 3. Design (zarhook.c / curhook.h / cursors.h)

**Network (pure, unit-tested):** `CurHub` in the host relay keeps the latest cursor per origin and a small ping queue per destination. Origin 0 (host) is native to every guest, origin 1 is
native to the host only, origin g >= 2 is native to nobody (the old relay dropped it). New private frames on the DLL **control channel** (never a game stream): `0x37 CUR`
(origin, visible, x, y), `0x38 MARK` (origin, x, y); self-test uplinks `0x39/0x3A`. With host + ONE guest no frame is produced. Per destination a batch at most every 40 ms carrying the LATEST
state of each origin; sends are non-blocking (a frame goes out only if the socket takes it at once; a half-sent rest is drained before any other control frame); pings: per-origin token
bucket (burst 6, 3/s), 8 queued per destination (oldest dropped), delivered once, in order, never back to the origin; leaving / absent origins get one clear frame; late joiners see only
cursors that are visible now. Every frame from the network is parsed strictly (exact lengths, origin <= 7, finite floats, |v| < 1e7).

**Display table (per machine):** host: fed by the relay for origins >= 2; guest: fed by the control frames. Shows every present player except me and except the player the game already
draws natively (host machine: guest 1; guest machine: the host).

**Drawing (loop-back detours):** four MinHook detours at instruction boundaries in the middle of the two functions: entry and exit of block A (`0x364153` = 7-byte RIP-relative
`cmp byte [0x655020],0`; `0x364523` = 8-byte RIP-relative `cmp qword [0x6550c0],0`) and of block B (`0x36F2BC`; `0x36F557` = 8-byte `movaps xmm7,[rsp+0x350]`). Asm stubs save all
16 GPRs and 16 XMM registers. At the entry: if extras exist, the game's own cursor state, name string and colour cells are saved and the first extra player's state is written
(visible = 1, x, y, name pointer/len, both colour cells = that player's colour). At the exit: while players remain, the next extra's state is written, the entry registers are restored and control
jumps back into the block (through the MinHook trampoline of the entry hook). After the last extra the game's own saved state is written back and the block runs one last time, so when it is
finally left the registers and every global are exactly what the unmodified game would have. Stack slots the block reads were written before the block; slots it writes it rewrites each
iteration. Verification: four FNV-64 code windows (both blocks, the Mark handler, the ping ageing) + the range-limit float; the colour cells must hold 0..1 floats at the first pass; the
stack pointer at exit must equal the entry's; one thread (the first to reach a hook) only; any anomaly -> state restored, feature off for the session, one log line. Pings are inserted
(game thread, at entry of block A, only in the game's own state conditions, <= 1.5 s old) into the game's own list with the guest flag. **Nothing hashed/simulated is read or written**:
the written globals are only referenced by the cursor/ping code and the draw code (xrefs of 0x655020..0x6550c0, 0x6c7d20/28 outside the name/UI readers were checked) and are restored
before the blocks are left.

Per-player colours: host and guest keep the configured colours (read from the game's cells at each pass), players 2..7 get green, reddish purple, yellow, white, red, grey (pairwise distance
> 0.45 in RGB, none close to host blue / guest orange; the name plate disambiguates the rest). **Pings can only be host-coloured or guest-coloured** (one flag byte per ping): every guest's
ping uses the guest colour; the ring has no name.

## 4. Not verified / limits

* Visual correctness (position, name, colour of the extra cursors on screen) was never seen: nobody can drive the UI in the test setup, and at the globe / lobby / co-op menu neither block is
  executed (observed: draw-site entries stay 0). The loop-back machinery itself is covered by `src\test\stub-harness.c` (real stubs + real loop engine + real MinHook patches on synthetic code
  with the same hazards: RIP-relative compares at the hook sites, callee-saved registers clobbered inside the block, stack slots, a stack argument, several early exits).
* The game has no cursor timeout, so none was added: a cursor disappears when its player sends visible = 0, leaves the session, or the mode ends.
