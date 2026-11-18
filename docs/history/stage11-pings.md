# Pings: where they are drawn, how the colour is chosen, and how stage 11 colours them per player

Tags: **[decompiled]** = Ghidra decompile (`stage10\analysis\decomp\362CD0.c`, `589E0.c`, `stage2\ghidra\decomp\2B3960.c`); **[disasm]** = llvm-objdump slices of the game exe
(`stage11\analysis\dis_pingloop.txt` and ad-hoc slices of 0x1403647ed..0x140364859, 0x1403a36e0..0x1403a37a0); **[inferred]**; **[test]** = stub harness. RVAs relative to the image base.

## 1. Entry layout and list [decompiled/disasm]
Base `0x65503c`, 8 entries x 16 bytes, count (i64) at `0x6550c0`: `{f32 x @0, f32 y @4, f32 age @8, u8 host_flag @12, u8 pad[3] @13..15}`.
* Local ping (`FUN_1400589e0`): requires the same state conditions as the Mark handler; flag = `(my side byte 0x6c7ba9 == 0)` = "I am host"; writes x,y (8 bytes), age 0.0, the flag byte,
  **and zeroes the 3 pad bytes** (a 2-byte store at +13 and a 1-byte store at +15); then sends Mark (kind 20).
* Mark handler (`coop_handle` case 0x14, 0x2B4146..): same layout, flag = `(0x6c7ba9 != 0)` = "the partner is the host"; **pad bytes zeroed** too. On a guest machine every received ping therefore
  has flag 1 (host colour); the guest flag (0) is only ever written for the local player's own ping on a guest machine, and for a ping received on the host from guest 1.
* Full list (count == 8): the entry with the largest age (ties: lowest index) is replaced by a copy of entry 7 (x/y as 8 bytes, age, and the **4-byte dword at +12 = flag + pad**), count-- , then the new entry is appended.
* Ageing (frame function, 0x3A36F2..0x3A378A, runs every frame while count > 0): `age += dt`; if `age >= max(ping_seconds 0x6afca8, min 0x60bf6c)` the entry is removed by copying the LAST entry over it
  (x/y, age, and again the 4-byte flag+pad dword), count--, and the moved entry is aged again. Nobody else removes entries; the co-op reset block zeroes 0x655020..0x6550c0.
  => every mover copies the whole 16 bytes, so **bytes 13..15 travel with an entry**, and every game insert writes them as zero.

## 2. Where the rings are drawn [decompiled/disasm]
NOT inside block A: they are drawn in the SAME function `FUN_140362cd0`, in a separate loop that starts exactly at block A's exit point `0x364523` (`cmp qword [0x6550c0],0` - the instruction stage 10
already hooks as "A exit"; with a looping pass the loop-back jumps back BEFORE this instruction, so the ring loop runs once, after the game's own last iteration) and ends at `0x364a69`.
Prologue (0x364523..0x36460a): reads ping_seconds (`0x6afca8`), ping_radius (`0x6afcac`), sets `r15 = 0x655048` (= &entry0.flag), `rdi = 0x6afc90`, `r13 = 0x6afc94`, `rbp = 0x6afca4`, jumps to the loop test
at 0x3647ed. Per entry (r15 = &entry[i].flag, r12 = i): position `xmm6 = [r15-0xc]`, age `xmm15 = [r15-4]`; then (0x3647fb..0x364840):

    cmp byte [r15],0 ; sete al                       ; eax = 1 for the GUEST flag (flag == 0)
    movsd xmm11,[0x6afc88] ; movsd xmm1,[0x6afc98] ; blendvps (mask = eax)   -> xmm11 = {R,G,0,0} from the host cell (flag != 0) or the guest cell
    movss xmm7  = flag ? [0x6afc90] : [0x6afca0]     ; B
    movss xmm10 = flag ? [0x6afc94] : [0x6afca4]     ; A

**The colour is read exactly once per entry, there**, into xmm11 / xmm7 / xmm10, and those registers are the only carriers afterwards (ring = the outer ring `FUN_140100250` with colour from xmm11/xmm7/xmm10 faded by
age, then two `FUN_1400c3100` strokes using `[rsp+0x3c0..0x3cc] = {xmm11 low 8 bytes, xmm7, xmm13*xmm10}`). The cells are not read again in the loop; elsewhere the cells are read only by block A (colour of the
dot, 0x3641c0..0x364209) and by block B. Host cells: RGBA at 0x6afc88..0x6afc94; guest cells: 0x6afc98..0x6afca4.
Then `0x364845 movd ecx,xmm6 / 0x364849 pextrd eax,xmm6,1 / 0x36484f shl rax,0x20 / 0x364853 or rcx,rax / 0x364856 mov rdx,rbx / call FUN_140072980` (world -> screen) etc.

Consequences for the options of the task:
* (a) presenting a player's pings inside the block loops: not applicable - the ring loop is outside block A's looped region (it runs once, with the game's natural state).
* (b) per-entry substitution at the single colour read: **possible and chosen** - but done on the three REGISTERS after the load, not on the cells (no global is written, nothing to restore).

## 3. Mechanism implemented (stage 11)
* Identification: a ping this mod inserts for another player (relayed Mark, `cur_ping_add`) carries `{0xC0|origin, 0x7A, 0x5C}` in the entry's pad bytes (never zero, so no native entry can look tagged) and
  keeps the guest flag. A game-native entry has zero pad. On a guest machine with index >= 2 an UNTAGGED guest-flag entry is that player's own ping (see section 1: the only way a flag 0 gets there). Host and
  guest 1 need nothing: their own / native pings already use the configured host / guest colours, which are exactly their cursor colours.
* Hook: one MinHook detour at RVA `0x36484F` (`shl rax,0x20 / or rcx,rax`, 7 bytes, no branch target inside, flags dead). The first candidate `0x364845` (`movd / pextrd`) was rejected by MinHook
  (`MH_ERROR_UNSUPPORTED_FUNCTION`: its length decoder does not handle the 0F 3A opcode) - found by the stub harness, which uses the real byte sequence. The stub saves all registers (as the stage 10 stubs), calls
  `cur_c_ping`, restores them and continues in the trampoline.
* `cur_c_ping` (render thread only): checks r15 is exactly one of the live entries' flag bytes (count 1..8, 16-byte aligned), reads flag + pad, picks the player (`cur_ping_who`), checks that xmm11 low 8 bytes,
  xmm7, xmm10 hold EXACTLY the floats of the host / guest cell chosen by the flag (otherwise the code is not what was analysed: nothing changed, feature off, one log line), and overwrites those three register
  values in the saved context with the player's cursor colour (`cur_palette`: host/guest = the configured cells, players 2..7 = the fixed palette). The context is restored by the stub. No memory is written.
* Tagging, ageing and eviction travel with the game's own 16-byte moves; the DLL keeps no ping table of its own (a table would need the same compaction logic and could drift from the game's list).
* Verification before hooking: two new FNV-64 windows: the whole ping ring loop `0x364523+0x334` and the local ping insert `0x589E0+0x1C0` (plus the stage 10 windows: block A, block B, Mark handler, ageing).
  If the hook cannot be created the extra cursors still work and pings stay guest-coloured (one log line). `cursors = 0` installs nothing; `role = off` installs no hooks at all.
* Own pings: drawn in the local player's own cursor colour on guests >= 2 (the untagged-guest-flag rule); host and guest 1 already are. So a ping has the same colour on every machine.

## 4. Not verified
* Visual result on screen (nobody can drive the UI): see the live notes in the report; at the globe / lobby neither the ring loop nor the blocks run.
* The own-ping rule relies on the game writing flag 0 only for the local ping on a guest; checked in the Mark handler and `FUN_1400589e0` (section 1), and guarded by the FNV windows.
