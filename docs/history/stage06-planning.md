# Planning in the co-op protocol: what G2 needs, what the game does (stage 6 investigation)

Static analysis (Ghidra 12.2 on `game-copy\zombies-arent-real.exe`, RVAs). **[decompiled]** = read in a decompile in `stage6\analysis\decomp\` (or `stage2\ghidra\decomp\`, `stage5\analysis\decomp\`),
**[captured]** = seen in a real frame of the stage 5 live log (`stage5\logs\zarhook-2152.log`, first 256 bytes of each socket call), **[inferred]** = my reading.
New decompiles made for this stage: `306410.c` (the per-frame plan tick = guest merge + host take), `319140.c` (coop_plan_edit_send), `346910.c` (coop_board_text), `34C0C0.c` (coop_plan_diff),
`3536F0.c` (apply a plan text to the board), `22F050.c` (host edit queue push), `303AA0.c` (plan state reset). Already available: `2B3960` (case 0xd/0xe/0xf, case 2), `2DFB10` (coop_try_start), `2E62B0` (Start), `35C660`, `35C1F0`, `3238D0`.

The `.prep` files in `game-copy\steam_cloud\plans\` are **binary** (magic `NMPL`, floats), not the line format: they cannot be used as text samples. Real text came from the captured frames instead
(see the limit at the end of A.1: the content of the board lines themselves was never decoded and is never parsed or changed by the DLL).

## A.1 Plan text grammar
* Frame layouts [decompiled 2B3960 0xd-0xf, 3238D0, 319140; captured]:
  `Plan (13, host->guest) = [13][u32 revision][u32 ack][u32 klen][key][u8 refused][u32 tlen][text]`,
  `Plan_Edit (14, guest->host) = [14][u32 edit counter][u32 0][u32 klen][key][u8 flag][u32 tlen][text]`, `Plan_Want (15)` same shape with empty text.
  Captured Plan_Edit: len 266 = 1+4+4+4+11("Miami, FL#1")+1+4+237. Captured Plan: len 598, rev 1, ack 0, text 569.
* Text lines (`\n` separated, a trailing `\r` is ignored) [decompiled coop_plan_blob 35C1F0, coop_plan_diff 34C0C0, coop_board_text 346910, 306410 loop, 35C660]:
  * `money = <v>` : the SENDER's planning money (one float/int per machine, global 0x6bf5c0). [captured: `money = 1159991296`]
  * `item = <i> <level>` x19, i = Loadout_Item 0..18 in table order 0x7f3a50 (identity): the SENDER's own battle-ability levels (global 0x6b7b38). [captured: 19 lines, 237 bytes with the money line]
  * board lines: `p <...>` / `g <...>` ("p" = plain placement, "g" = guest-owned in the host's text; coop_board_text rewrites `p ` lines the owned-set knows into `g `), and, **in a Plan_Edit only, as a diff**, `+ <line>` / `- <line>`.
  * Start text additionally has `gitem = <i> <level>` x19 and `gmoney = <v>` (host record of the guest) [decompiled 2DFB10, 35C660]. A host **Plan carries NO gitem/gmoney** (coop_plan_send = coop_board_text(coop_plan_blob)).
* A guest's Plan_Edit diff = coop_plan_diff(base, current) [decompiled]: `money = ...`, 19 `item = ...` lines (always all 19, from the CURRENT local state, even when only a placement changed), then `+ line` for lines added and `- line` for lines removed
  (matched by multiset count). coop_plan_edit_send also updates the guest's own owned set (0x6c7f00) from the `+`/`-` lines and bumps the counter (0x6c7ecc).
  The first edit after receiving a Plan is an edit of the board against itself: money + items only (that is the constant 266-byte edit in every capture).
* Limit: the payload of `p `/`g `/`+ `/`- ` lines (entity description) was not decoded. The DLL only looks at the first 2 characters and keeps those lines byte for byte.

## A.2 How the guest's loadout travels
* [decompiled 306410 lines ~649-1399] The host queues each Plan_Edit (22F050), and per edit: `local_868 = copy of 0x6c7fa0` (host's record of the GUEST loadout, 19 x i64), every `item = i level` line of the edit overwrites `local_868[i]`,
  then `coop_gates_trespass` decides; **if not refused** `0x6c7fa0 = local_868` and `gmoney 0x6c8038 = money line of the edit` (+ flag 0x6c803c). If refused: "plan edit %d refused ...", loadout NOT taken.
  The host's own money/loadout are re-read from its own blob (coop_plan_blob) for the Plan it sends, never from an edit.
* Start (coop_try_start 2DFB10) writes `gitem` from 0x6c7fa0 and `gmoney` from 0x6c8038 [decompiled]. So today: Guest seat loadout = whichever guest's latest accepted edit (with two guests: the last one to talk).
* A guest never takes loadout/money from a received Plan: the guest applies the Plan text via FUN_1403536f0(text, flag=0), which keeps its own money/loadout (flag=1 would copy the `item` levels into 0x6b7b38, only used on the host path
  after merging an edit, with the HOST's own text) [decompiled 3536F0 lines 89-95, 306410 line 1478]. coop_plan_read (loadout parser) is called only from Start (2E62B0).
  => **a Plan received by G2 can not overwrite G2's loadout UI; no rewrite of host->G2 Plan frames is needed.** The DLL still scans every host Plan and logs `PLAN3 WARN` if a gitem/gmoney line ever shows up.
* Therefore the host DLL must keep G2's `item`/`money` lines out of what the host game reads (else G2 overwrites G1's gitem/gmoney): it strips them from G2's edits and keeps G2's levels itself.

## A.3 Start's stock formula (smallest callable piece)
No smaller function exists: the partner (Guest) seat's stock is built **inline** in `2E62B0` (lines 375-446) and the Host seat's by FUN_140234230 (a 150 KB function). So the DLL reimplements the formula and checks it live (below). [decompiled 2E62B0]
For each Loadout_Item k (0..18), stock index s = i2s[k] (k=0 Bomber -> 8; k>=1 -> byte table 0x60b74c[k-1] = 0,7,10,9,14,16,20,21,22,31,32,33,26,34,35,36,37,38 read from the exe; Stock_Item enum values are the identity):
`level<1 -> 0 ; k==1 (Police) -> max(level,1)*max(police_per_level,1) ; cooldown[k] <= 0 -> max(charges[k],1)*level ; else 1.0f`; stock indices no item maps to stay 0; cheat flag (0x6d5608) -> 1,000,000.0f for every mapped index.
Config inputs (all read from the running game): police_per_level i64 @0x6af9a0, cooldown f32[19] @0x6b0510, charges i64[19] @0x6b05f8, 1.0f @0x60bbd8, cheat byte @0x6d5608. Recharge counters and spent counters are zeroed.
Live example in the stage 5 log (loadout Bomber=1 Police=1) -> stock Police=20, Bomber=1: matches (police_per_level=20, charges 1).
Safety: at every Start each machine recomputes BOTH seats' stock from the seats' own levels and compares bit for bit with what the game just built (and requires recharge/spent = 0). Any difference => P_g2 falls back to the stage 5 copy of the Guest seat and says so (`PLAN3 P_g2 FALLBACK`).
Not verifiable offline: whether the Host seat's FUN_140234230 path agrees with the formula (the check will tell on the first live battle; a both-seats-empty check is flagged WEAK).

## A.4 Money / budget
* [decompiled] Placement spending is local: FUN_14028a050 subtracts from the machine's own 0x6bf5c0 while planning; the SP loadout budget is checked by the client UI (13E7F0/159520) against the local balance. The host merge (306410) takes the edit's `money` only as a record (0x6c8038) and **compares nothing**; coop_gates_trespass (343100) was not read, I found no money argument in its call (`coop_gates_trespass(parsed, owned, lines, 1, ctx)`) [inferred: it checks gate/wall ownership only].
* Consequences: two guests each spend their own local money; the host can not refuse an overspend by either. Start's `gmoney` = G1's last accepted money (G2's money line is stripped), both guests set their battle money from it. There is no money in battle, so this has no sim effect.
* Chosen behaviour: do not touch money at all except stripping G2's `money` line (so it can not overwrite G1's gmoney). G2's loadout spending is validated by G2's own client only; the host DLL does NOT validate it. Stated plainly in the README.

## A.5 Edit conflicts
* [decompiled 306410 lines ~299-516] A guest holds a received Plan until its own pending edit is acknowledged (ack >= its counter) or a timeout (0x6c7ed4 accumulates dt against a config value) expires, then applies the Plan text to its board; if the Plan was flagged refused or ack < counter (timeout) the pending local edit is dropped ("coop.flash.plan_refused"). So a guest's unacked edits are never overwritten by a Plan carrying someone else's changes; they are overwritten only on refusal/timeout.
* With two guests the ack must therefore be per guest: otherwise G2 would treat a Plan answering only G1's edit (host ack = max counter seen) as acknowledging its own newer edit, apply the Plan early and lose its placement from its board until the next Plan. The host DLL renumbers both guests' counters into one merged space and translates the ack per recipient (relay.h `r_plan_edit` / `r_plan_from_host`, plan3.h PMap): ack_g = original counter of g's last edit whose merged id <= host ack (G1's counters before the DLL took over are an identity region). The refused flag is per batch in the game: it is delivered only to the guest(s) that had an edit in the batch (conservative).
* Counters restart in every planning session (303AA0 is run while a battle is on, on all machines): the DLL clears its map at the host's Start; the translation uses "last matching entry", so a host reset can not confuse it.

## Decisions that follow
* Placements: G2's edits go to the host through the merged guest stream; ownership stays with the shared Guest seat (G2 can edit G1's placements, and vice versa).
* Loadout: G2's latest complete (19-line) edit = G2's loadout. Frozen at the host's Start, announced in a private frame 0xF8 ahead of Start, used by all three machines to build P_g2 with the formula above.
* Ready: the host game's Start condition is the Guest seat's Ready (2B3960 case 2: flag != 0 -> partner ready, flag == 0 -> not ready, then coop_try_start). The DLL holds one guest's Ready until the other's arrives, passes an un-ready on, and retracts a G1 Ready the host saw before G2 joined.
