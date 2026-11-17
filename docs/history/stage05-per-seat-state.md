# Per-seat state in Zombies Aren't Real co-op, and whether G2 can get its own ability pool

Static analysis only (Ghidra 12.2 on `game-copy\zombies-arent-real.exe`, image base 0x140000000, all addresses are RVAs).
Tags: **[decompiled]** = read in a decompile (function RVA given; file in `decomp\`), **[inferred]** = my reading, not proven.
Helper scripts used: `scripts\run.ps1` (headless wrapper, read-only project), `XRefRange.java`, `DumpBytes.java`; raw xref dumps in `out\`.

## 0. Short answer

* The game keeps exactly two "seats" worth of battle-ability state, as plain globals: a **loadout block** (19 x i64 levels) and a **stock block** (39 x f32 charges + 19 x i64 recharge counters + 19 x f32 spent counters). "Mine" lives at 0x6b7b38 / 0x6b8038, "partner" at 0x6c8040 / 0x6c80d8. They are exchanged by `FUN_1402f0f30` (swap) around every partner command and around the partner's per-tick recharge. There is no side argument anywhere; "who" is "which block is currently in the mine slot".
* **Money is not shared and is not a battle thing.** There is no money in battle at all. Planning money is one float per machine (0x6bf5c0); the Start plan carries `money` (host) and `gmoney` (guest) separately.
* **Third pool: feasible in principle without rewriting the sim, but only as a large, fragile hook job (about 8 hook sites, an asm stub, role-specific slot juggling, a canonical-hash trick).** Nothing statically rules it out; nothing here can prove it stays in sync. See section 5 and the ranking in section 8.
* **Best bang for the effort: (1) post-Start doubling of the Guest seat's stock (about 20 lines), optionally plus (2) a fair-share gate on `FUN_14028a050`.** Both are deterministic-safe. Config.ini doubling is the same idea but also doubles the Host.

---

## 1. Inventory of per-seat state

### 1.1 The swapped region (what `FUN_1402f0f30` exchanges) [decompiled 2F0F30]
The function copies 0x98 + 0x184 bytes in each direction (read the whole function: it is a straight load-all / store-all swap):

| Field | "mine" addr | "partner" addr | Size / type | Meaning | Sim state? | In hash? |
|---|---|---|---|---|---|---|
| Loadout levels | 0x6b7b38 | 0x6c8040 | i64[19], index = `Loadout_Item` (Bomber=0, Police=1, Heli=2, Stungas=3, Firebomb=4, CallArms=5, APC=6, Rally=7, Bus=8, Missile=9, Medevac=10, Dozer=11, Tank=12, Cure=13, Nuke=14, Demolition=15, SeekDestroy=16, Cluster=17, AC130=18) | SP-bought level of each battle ability. 0 = not on the bar. | yes (feeds start stock, recharge rate, cap) | no |
| Stock | 0x6b8038 | 0x6c80d8 | f32[39], index = `Stock_Item` (Police=0 ... Bomber=8, Heli=7, ... AC130=38; typeinfo main.Stock_Item) | charges / units currently available | **yes** | **yes** (only this array) |
| Recharge counters | 0x6b80d8 | 0x6c8178 | i64[19], index = Loadout_Item | ticks accumulated toward the next charge (0 when nothing to recharge) | yes | no (effect shows up in Stock) |
| Spent counters | 0x6b8170 | 0x6c8210 | f32[19], index = Loadout_Item | cumulative spend per ability this battle; used for stats / hotkey auto-pick | no (stats/UI; swapped only because it sits in the block) [inferred] | no |

Partner offsets are mine + 0x10508 (loadout) and mine + 0x10a0 (stock block); the partner stock block is contiguous 0x6c80d8..0x6c825c = 0x184 bytes.
Evidence: swap body [decompiled 2F0F30]; hash reads [decompiled 36C1E0 lines 367-457]; Start init [decompiled 2E62B0 lines 293-330, 378-475]; xref census (`out\xr_*.txt`): the partner ranges 0x6c8040..0x6c825c are referenced **only** by `2F0F30`, `2E62B0` (Start) and `36C1E0` (hash). That is the key structural fact: nothing else in the game can see the partner pool except through the swap.

Tables needed to interpret indices (bytes dumped to `decomp\tables_dump.txt`): Loadout_Item -> Stock_Item via byte table 0x60b74c (Police->0, Heli->7, Stungas->10, Firebomb->9, CallArms->14, APC->16, Rally->20, Bus->21, Missile->22, Medevac->31, Dozer->32, Tank->33, Cure->26, Nuke->34, Demolition->35, SeekDestroy->36, Cluster->37, AC130->38, Bomber(0)->8). Executor kind (0..0x15) -> Stock_Item via byte table 0x608a50: `0,8,9,10,7,14,0,13,16,20,21,22,31,32,33,26,0,34,35,36,37,38`.

### 1.2 Per-machine state that is NOT swapped but is seat-flavoured
| Field | Addr | Meaning | Sim? | Notes |
|---|---|---|---|---|
| Reservation ("queued") | 0x6c7d44, f32[39] (ends exactly at 0x6c7de0) | stock reserved by the local player's clicks that are stamped but not yet executed | no, presentation/UI | [decompiled 28A050, 12FAF0, 3D0EC0 @3DD740-3DD766]. Only the local seat ever adds to it (click path in lockstep); released only when MY command is applied. Zeroed at Start (2E62B0). |
| Planning money | 0x6bf5c0, f32 | placement budget | no (not hashed) | Start sets it from `money` (host) / `gmoney` (guest) [decompiled 2E62B0 lines 330-340, 35C660 parse]. Spent only when `bf5c8 == 0` (planning) [decompiled 28A050]. |
| My side | 0x6c7ba9 (also 0x6c7c60) | Host=0 / Guest=1 | - | read by ~130 functions (xref list), mostly UI/coop; the **executor path does not read it** (none of 1FB780, 439A20, 42DEB0, 427490, 4328E0 are in the xref list). |
| Hold flags / release ticks | u8[2] 0x6c7e00, i64[2] 0x6c7e08 | see section 7 | pacing only | |
| Command log | 0x6c7548 (0x50-byte records) | replay/retry record of every applied command (both seats), records carry no side [decompiled 3D0EC0 8526-8555, 7960-7990] | n/a | at replay playback they run on the *mine* slot only [inferred]. |
| Loadout snapshot for RETRY | 0x6c75f0 (0x98 B) | copy of **mine** loadout taken by FUN_140184130 | no | partner loadout not snapshotted [decompiled 184130]. |

### 1.3 Simulation vs presentation
Simulation (must be identical everywhere): loadout levels (only read at start-stock init and in the recharge tick), stock, recharge counters. Of these only **stock** is hashed; the counters and levels are covered indirectly (if they differ, stock soon differs). Presentation only: reservation (0x6c7d44), spent counters, planning money, hold flags (see 7), the toolbar.

---

## 2. Who touches the blocks

### 2.1 Partner block (0x6c8040..0x6c825c): only three functions [decompiled xref census]
1. `FUN_1402f0f30` swap. Call sites (all six, from Ghidra xrefs): in `FUN_1402e62b0` (Start) at 2E6CAA and 2E6ED0; in the sim tick `3D0EC0` at **3DD16F / 3DD179** (partner recharge tick) and **3DD7AF / 3DD7C6** (partner command execution) [disasm `decomp\3D0EC0_disasm_*.txt`].
2. `FUN_1402e62b0` Start: parses the plan text, writes both loadouts, builds both stocks (below).
3. `FUN_14036c1e0` state hash.

### 2.2 Per-tick update (the recharge) [decompiled 188D00, 3D0EC0]
`FUN_140188d00` is the whole recharge/unlock tick. It runs for all 19 loadout items: if level >= 1 and the item has a cooldown (`DAT_1406b0510[item] > 0`) and stock is below cap (cap = max(charges,1) x (1, or level x officers for Police)) it increments `b80d8[item]`; when the counter reaches the item's tick requirement (cooldown / (1 + level bonus) / dt) it resets the counter and adds one charge to `Stock[map(item)]` (clamped). While the first-use lock runs (`FUN_1402a6ec0(item) - clock(0x6d7d58) > 0`, i.e. `unlock_seconds`) the counter is held at 0. Guard: battle running (`bf5c8 == 1`) and not the cheat/infinite flag (`d5608`).
* Mine: called unconditionally at 3D4EAD in the sim step [decompiled 3D0EC0 line 2975; **is it reached on every step I did not verify**].
* **Partner: ticked too**, inside the lockstep branch: `d38++; swap; 188D00; swap` at 3DD16F-3DD179 [decompiled 3D0EC0 lines 8288-8295, disasm 3DD160-3DD180]. So both seats recharge once per tick, deterministic on all machines. With all default abilities `cooldown_seconds = 0` (config.ini census: every ability in the game-copy config has cooldown 0) the recharge never actually runs for them; they are pure "charges x level" pools.
* Unlock timers are NOT per seat: `unlock_seconds` is a global per ability compared against the shared sim clock 0x6d7d58.

### 2.3 Command execution [decompiled 3D0EC0 8359-8520, 1FB780]
Per tick the batch (sorted by (side, seq)) is applied; for each Deploy (op 0, kind < 0x16):
* mine (`entry.side == DAT_1406c7ba9`, compare at 3DD796): release the local reservation `c7d44[map[kind]] -= cost` (cost = unit count for kinds 0 and 7, else 1.0; clamped at 0), run executor directly.
* partner: `swap; executor; swap` (3DD7AF..3DD7C6). **At 3DD7AF the entry pointer is in RBX** (`cmp [rbx+8], al` at 3DD796; callee-saved, so still valid at the swap call). `entry+8` = side byte, `entry+0xc` = seq (where the stage-4 DLL stores `(guest idx << 24) | seq`), `entry+0x10/0x18` = payload ptr/len.
* Both: `c7d40 = 1; c75a0 = 1` around the executor. Inside the executor the debit is `FUN_14028a050` which, because c75a0 is set, subtracts directly from `Stock[item]` of whatever slot is currently "mine" [decompiled 28A050; executor default case also debits Stock[0]/[13] directly, 1FB780 lines 73-94].
* Click path (UI, `271A40`, `427490`, `4328E0`, ...): `FUN_14028a050` is the **gate**: `available = FUN_14012faf0(item)` (= Stock - queued deploys - reservation); if enough it adds the cost to `c7d44[item]` (lockstep) and `b8170[loadout item]`, then the deploy is stamped through `FUN_14035db40` -> `lockstep_stamp`. Not enough -> flash message, nothing stamped.

### 2.4 Start / battle start: how each seat gets its loadout and stock [decompiled 2E62B0, 35C660, 35C1F0, 234230]
* The Start payload is a text plan. `coop_plan_read` (35C660) parses lines `money=N`, `item <i> <level>` (host's loadout), `gmoney=N`, `gitem <i> <level>` (guest's loadout) plus the board lines. The sender side `coop_plan_blob` (35C1F0) writes `money=%v` from 0x6bf5c0 and `item <idx> <level>` from the sender's *own* b7b38. **Each seat's loadout is its own player's SP allocation.** (The host builds the combined text; it also runs 2E62B0 on the same text itself: `coop_try_start` calls it at 2E0204, guests via `2B3960` case 7.)
* 2E62B0 role mapping (lines 205-330): host: mine = `item`, partner = `gitem`; guest: mine = `gitem`, partner = `item`. Levels are copied with **no clamp**. Money: host `bf5c0 = money`, guest `bf5c0 = gmoney` if present else unchanged.
* Stock init (same formula for both seats): level < 1 -> 0; Police -> max(level,1) x max(DAT_1406af9a0,1); cooldown>0 -> 1.0 charge; cooldown == 0 -> max(charges_per_level,1) x level. Cheat flag -> 1,000,000.0. Mine: via `FUN_140234230` (ready_start, 234230 lines 2135-2205). Partner: inline in 2E62B0 after `swap` (lines 378-440), then recharge counters and spent counters zeroed (lines 441-475), `swap` back. Then lockstep is (re)initialised, the c7d44 reservation zeroed, a Start-time hash is sent.
* Enter planning (`FUN_140438190`) zeroes **mine** stock only; the partner block is stale until the next Start [decompiled 438190].

### 2.5 HUD / toolbar
Reads "mine" directly, with no side argument: `FUN_14012faf0(item)` (available), `FUN_1402b3470` (recharge fraction: reads b7b38 level, stock), `FUN_14019fc10` (seconds to next charge: reads b80d8), `FUN_140135920` (draws the button), `FUN_1401e53f0` (hotkey auto-pick, reads b8170) [decompiled]. The frame function `3A20C0` also calls some of these; it could not be decompiled (documented hang), but the xref census shows it never touches the partner ranges.

### 2.6 Hash [decompiled 36C1E0]
`Coop_Hash_Part.Stock` = the 39 f32 of the mine block (b8038..b80d4) and of the partner block (c80d8..c8174), arranged host-first by `ba9`. Loadout levels, recharge counters, spent counters and c7d44 are **not hashed**. (The other nine parts do not read per-seat blocks.)

### 2.7 Save / replay
No savegame of mid-battle state touches these. RETRY snapshot (`184130`) saves mine loadout to 0x6c75f0; the persistent campaign loadout is read/written by `1D6EE0`/`151E90` (xref census; not read in detail). Replay records (0x6c7548) have no side and execute on the mine slot [inferred].

---

## 3. Is money shared?
**No, and it does not exist in battle.** [decompiled 2E62B0, 35C660, 28A050; config.ini [economy]: "There is NO money during the battle"] Budget is the single float 0x6bf5c0 per machine, used only while planning (`bf5c8 == 0`). Host and Guest get separate figures (`money` / `gmoney`) in the Start plan. It is not in the hash. In battle the only per-seat currency is the Stock array (SP is spent on the loadout screen before battle; its budget check is `FUN_1401324d0` vs `FUN_14013e7f0`, a per-seat sum of cost x level [decompiled 13E7F0, 159520]). The single `money` figure in the log is the local machine's own number [inferred].

## 4. Ownership of placements
* Planning placements are owned at plan level, not stored as a per-entity side byte in the sim: the plan text has host and guest board lines (`p ` / `g ` prefixes, `- ` deletions), and ownership checks are string-set lookups: `coop_plan_trespass` (3447D0) calls `coop_plan_diff` then `coop_line_find` against my owned set (globals 0x6c7f00/0x6c7f08, 16-byte entries) and `coop_gates_trespass` for gate/wall cases; texts `coop.flash.not_yours`, `coop.flash.gate_theirs`, `coop.owned_by` match [decompiled 3447D0, 346910; en.lang].
* In the sim tick / executor, entities carry no seat: the executor and its callees never read `ba9` [xref census], and the hash parts are Count/Positions/Kinds/Health/Ids/Buildings/Walls/Stock/Clock/Grid, so ownership is not hashed [decompiled 36C1E0 / typeinfo].
* **Could not determine:** whether some sim struct keeps an owner (typeinfo shows an `owner@8` field in an unrelated 24-field struct), because the frame function 3A20C0 cannot be decompiled.

---

## 5. Third ability pool through the swap mechanism

### 5.1 What the evidence says
Favourable [decompiled]:
1. The pool is plain globals, 540 bytes per seat, and **the partner copy is touched only by the swap, Start, and hash** (section 2.1). A DLL can hold a private third copy and move it in and out with memcpy.
2. The six `FUN_1402f0f30` call sites are distinct and individually hookable (return addresses 3DD174 / 3DD17E tick; 3DD7B4 / 3DD7CB exec; 2E6CAF / 2E6ED5 Start). The tick itself calls only `188D00` for the partner, which the DLL can call too (`void f(void)`, no args).
3. At the exec swap (3DD7AF) the batch entry is in RBX, so a naked asm stub can read `entry->seq >> 24` (the stage-4 canonical key) and know which guest's command is running. Alternative without asm: count executor calls against `0x6c7ea0` batch order (needs replicating the skip rules for malformed payloads and ops 1/2).
4. The executor path never consults `ba9`; it is seat-agnostic; it only sees whichever block is in the mine slot.
5. Recharge is per-seat and deterministic (section 2.2); default config has no recharge anyway.

### 5.2 Design that fits those facts
Keep three pool images {H, P1, P2}. The mine slot always holds the **local** player's pool, so the toolbar, `FUN_14012faf0` and the reservation logic stay correct with no change: G2's HUD shows P2, G1's shows P1, the Host's shows H. The partner slot is a **cache**: before a foreign command the DLL stores the resident pool and loads the command's origin pool into the partner slot, then lets the game's own swap run.
* Entry -> pool: host key (< 1<<24) -> H; `seq>>24 == 1` -> P1; `== 2` -> P2.
* **Side tagging.** Today the guest DLL re-tags the other guest's commands as `my_side` so they execute directly on mine. That must stop: a foreign command must take the swap path (`side != ba9`). Sort order must still be host < G1 < G2 on all machines: G1's commands on G2 tagged side 0 (sorts with the host, after host seqs because of the 1<<24 key); G2's on G1 tagged side 2; host machine unchanged (both side 1). Because the comparator is `(side, seq)` [decompiled 3D0EC0 @3DD325, stage 4 README], this keeps the canonical order without hooking the comparator.
* **Per-tick ticking.** The game ticks "mine" and "whatever is resident in partner". The DLL must tick the third pool itself: at the tick swap-in (return 3DD174) make pool Y1 resident, let the game tick it; at swap-out (return 3DD17E) after the original returns, make Y2 resident and call `swap(); 188D00(); swap()` directly.
* **Start.** After `2E62B0` returns, set P1 = P2 = copy of the Guest pool (host: partner slot; guests: mine slot), H = the host pool, per role. Both guests get the same size pool because G2's own plan is not forwarded (stage-4 README) [inferred]. Hash sent inside 2E62B0 is unaffected (pools equal at that time).
* **Hash.** Everything the game hashes is mine+partner. For all three machines to produce the same value the DLL must, around `lockstep_my_hash` (0x362820, called at 3DD970 and 2E728E), arrange (mine, partner) = (H, P1) in host-first order: host: partner slot <- P1; G1: nothing (mine = P1, partner = H); **G2: swap mine (P2) with P1 and back**. P2 is then not covered by any hash; divergence of P2 shows up only through later entity changes.

### 5.3 What would be hooked, per role
| Role | mine slot | hooks needed |
|---|---|---|
| Host | H | exec swap-in (load P1/P2 into partner by origin), tick swap pair (+ extra P2/P1 tick), Start post-hook (clone Guest pool), hash pre/post (P1 resident). `hk_cmd` already knows origin (relay map). |
| G1 | P1 | exec swap-in (H or P2 into partner), tick pair + extra tick, Start post-hook, `hk_cmd` re-tag change (G2's commands side 2 instead of my_side), reservation behaviour changes (see below). |
| G2 | P2 | same as G1 mirrored (G1's commands side 0), plus the hash dance with P1. |

### 5.4 What breaks / risks
* **Hash.** Covers exactly two blocks; handled only by the canonical-pair trick above; P2 effectively unhashed.
* **`ba9`-indexed two-slot things**: hold arrays (7), the hash orientation, `ba9==1` branches in start code. None blocks the idea, but `(ba9==1)` hash ordering must be kept intact while the DLL moves blocks.
* **Reservation c7d44** is per machine and now correct (the other guest's commands no longer release my reservation). Today they do (clamped at 0), a small HUD inaccuracy in the shipped mod [inferred from 3DD740 + stage-4 re-tag].
* **Exec stub fragility.** RBX trick depends on this build's register allocation in 3D0EC0 (disassembly confirms for this binary only); breaks on any game update. Calling the game's swap/188D00 from the DLL mid-tick is safe only if no other thread is in the sim (the tick is single-threaded in `3A20C0`, not verified).
* **Replays / retry**: command log has no side; replays would run everything on the mine slot [inferred]; RETRY snapshot saves only mine loadout (fine for mine, but private pools must be re-seeded at the next Start, which the Start hook does).
* **Not provable statically:** that no code outside the xref-visible set (e.g. computed addresses off 0x1406af680, as the compiler did for 0x6c7d44) reads the stock; I saw such an indirect form only for c7d44 and Ghidra still resolved it. Whole-frame function 3A20C0 not decompiled.
* **Verdict: not "needs a rewrite of the sim", but also not a small patch.** It is roughly the hardest thing the DLL has attempted: 7-8 hook sites inside the sim tick, an asm stub, three role-specific hash/slot sequences, no way to run it here. Expect several desync iterations.

---

## 6. Cheaper alternatives

### 6a. Soft split (DLL-enforced fair share)
* **Best hook: `FUN_14028a050` (0x28A050), the spend gate**, `bool f(u64 stockItem, float cost, float, float, ctx)`. Apply the policy only when `bf5c8 == 1 && d30 != 0 && c7d40 == 0 && c75a0 == 0` (click path; the executor re-enters it with c75a0 = 1 and must be left alone). Returning 0 makes the caller treat it as "not enough"; nothing is reserved, nothing is stamped, so no c7d44/b8170 leak. Refusing later at `lockstep_stamp` (0x35E050) or `FUN_14035db40` (kind in CL, payload offsets: [0]=op, [1]=kind (< 0x16), count @0x1a) would leave the reservation and the spent counter incremented, so I recommend against it.
* **Reading counts reliably [decompiled]:** `((float*)(base+0x6b8038))[item]` is the current Stock of the shared pool on a guest (mine slot); `FUN_14012faf0(item)` (void-ish `float f(byte)`) is the game's own "available now" (stock minus queued minus reservation); kind -> item table at 0x608a50. Only charges ever spent are visible: usage by the other guest must be counted by the DLL from the commands it already sees (own: `hk_stamp`, foreign: `hk_cmd`; every machine sees the same ordered stream).
* **Policy sketch:** per item keep `used[g]`; allow guest g to spend if `available >= 2` or `used[g] <= used[other]`. Pure local policy: it changes which commands get stamped, never any sim state, so zero determinism risk. Races (both click the last charge before seeing each other) still resolve deterministically at execution: the second executor call finds stock 0 and flashes "not enough" on every machine.
* Limitation: it divides a pool, it does not create charges. The bar still shows the shared number.

### 6b. Doubling
* **config.ini** `charges_per_level` / `charges` / loadout SP: global per ability, used for both seats (same tables DAT_1406b05f8 / b0560 in 188D00, 234230 and the Start partner init) so it doubles the Host's pool too, and all three machines must carry the same config (settings-hash check, `coop.flash.settings_differ`). Zero code. Because every default ability has `cooldown_seconds = 0`, only `charges_per_level` matters.
* **Guest-seat-only doubling (recommended)**: post-hook `FUN_1402e62b0` (0x2E62B0; `void f(u64 id, slice* payload, ctx*)`; runs on host via coop_try_start 2E0204 and on both guests via 2B3960 case 7, i.e. identically everywhere) and multiply the Guest seat's `Stock[]` entries by 2: host: partner stock block 0x6c80d8 (f32[39]); guests: mine stock block 0x6b8038. Only touch ability items (index set from the tables above; skip Wall=15, Corridor=11, Hold=12 etc. if they represent non-ability stock) [inferred which indices matter]. The Start-time hash inside 2E62B0 is computed before the post-hook but identical on all machines; later hashes all include the doubled values. Deterministic by construction. Do **not** double the loadout levels instead: RETRY snapshots mine levels at 184130 and the next plan would resend doubled `item`/`gitem` (could not determine snapshot order vs Start).
* Still one shared Guest pool (G1 and G2 can starve each other); combine with 6a for fairness.

---

## 7. Menu_Hold attribution (side question)
Facts [decompiled]:
* op 2 handler (3D0EC0 @3DD4xx lines 8559-8577): `if (e08[entry.side] < tick) { e00[entry.side] = 1; log }`.
* Release: local close (2D02D0) sets `e08[mySide] = max(...)`, `e00[mySide] = 0` and sends kind 0x15; the receiver handles kind 0x15 with the side **hard-wired to the other side** (2B3960 case 0x15 lines 1545-1553; the stage-4 `apply_guest_menu_off` writes `my_side` instead).
* Consumers of e00 for gameplay pacing read **both** bytes symmetrically: `FUN_1400844b0` (frame dt scale), `FUN_140028570` ("sim running"), `273300`, `4ECD0`, `44DC80` (any hold -> no time passes). Only `44DC80` discriminates: `e00[!my] != 0` -> `coop.status.partner_menu` ("{name} is in the menu"), else `e00[my]` -> `my_menu`.
* `FUN_140375660` (how many ticks may run) indexes `e08[entry.side]` for queued op-2 commands: a hold not yet released (`e08[side] < tick`) lowers the allowed tick to the hold tick.
* **Hash:** state hash reads none of 0x6c7e00..e28 (only 0x6c7e30, a settings hash, as part 9) [decompiled 36C1E0 line 617]. The queue entry's side/seq are read only by the sort and by the paths above.

Answer: **yes, it can be done without affecting determinism**, on G2 tag G1's foreign `Menu_Hold` as side 0 (host) instead of my side (and symmetric on G1). It changes only pacing/labels: the command has no sim effect, the sort position of a Menu_Hold among the host's commands cannot change any other command's relative order, and the hash does not read hold state. Conditions: (1) the foreign Menu_Off for that guest must then update `e08[0]/e00[0]` (change `apply_guest_menu_off` to write side 0 for a guest's release that corresponds to a side-0-tagged hold), or `FUN_140375660` will hold G2's sim at the hold tick until the host releases; (2) the hold would share the Host's flag: if the real Host also holds, the Host's Menu_Off (kind 0x15, `e08[0]`) can mark G1's hold released early on G2 (sim then bounded only by the seals G1 stops sending) and `e00[0]` clears early (label disappears while G1 is still in the menu) -- cosmetic; (3) the label would show the **partner name** string (0x6c7d20: the Host's name), not G1's, unless the DLL overwrites that string for the duration [inferred]. Net: you trade "PAUSED for both players while your menu is open" for "Host is in the menu", which is also wrong. Only worth it if the DLL also rewrites the name string. Low value; I would leave it.

---

## 8. Recommendation (ranked by effort vs risk)

| # | Option | Effort | Desync risk | Gives |
|---|---|---|---|---|
| 1 | **Guest-seat stock doubling after Start** (6b) | ~1 hour, one hook (2E62B0 post) | very low (all machines apply the same transform at the same point; stock is hashed so any miss is detected at the next hash) | Guests collectively have 2x what one guest seat had (as if two players) |
| 2 | **Fair-share gate on 0x28A050** (6a), best on top of 1 | ~half a day, one hook + usage counters | none (local policy; no sim state touched) | prevents one guest eating the shared pool; UI still shared |
| 3 | config.ini doubling | zero code | none | doubles Host too; all three configs must match |
| 4 | Leave shared | none | none | complaint remains |
| 5 | **True third pool** (section 5) | days; ~8 hooks incl. asm stub + canonical-hash dance; cannot be tested statically | high; needs iterative live desync testing | real independent G2 pool, correct HUD per player |

**Proof of concept of the top option (1)** hooks: `FUN_1402e62b0` (post): role from `ZAR_ROLE`; host multiplies `*(float*)(base+0x6c80d8+4*i)`, guests `*(float*)(base+0x6b8038+4*i)` for the ability stock indices {7,8,9,10,14,16,20,21,22,26,31..38 and 0 for Police if wanted}; log before/after values; verify with the existing `HASHCHECK` lines. Then a follow-up gate hook on `FUN_14028a050` for fairness.
**If the user insists on a third pool**, the PoC must hook, in order: (a) the swap's two exec-site return addresses 3DD7B4/3DD7CB (load origin pool into partner slot using RBX at 3DD7AF), (b) the tick pair 3DD174/3DD17E (+ direct `swap/188D00/swap` for the other pool), (c) `2E62B0` post (clone pools), (d) `lockstep_my_hash` 0x362820 pre/post (canonical pair), (e) `hk_cmd`/`apply_guest_menu_off` re-tag changes (G2's commands side 2 on G1, G1's side 0 on G2), plus a stress test that logs pool contents each tick on all three machines.

## 9. Could not determine
* Whether `188D00` at 3D4EAD runs exactly once per sim step on every path of `3D0EC0` (single call site seen, ordering relative to lockstep_take inferred from line order).
* Any reader of the stock/loadout hidden inside the undecompilable frame function `3A20C0` (xrefs show no partner-range access; mine-range access there is HUD-only as far as the callers show).
* Where a per-entity owner (if any) lives in the sim; how the host's Start text obtains `gmoney`/`gitem` (the merge `coop_plan_take_merge` 306410 was not read in detail).
* Whether `FUN_140184130` (RETRY snapshot) runs before or after Start's level copy.
* Whether making G1's hold Host-attributed is acceptable cosmetically (needs a live run).
