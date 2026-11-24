# retarget - retargeting the zar-coop mod to a new build of `zombies-arent-real.exe`

The mod (v22.0) is built against ONE exact exe (SHA-256 `EFB71609...E3E3`, game v0.44.0, Steam build 26799228) and depends on ~150 exact locations in it. When a game update rebuilds the exe, those
locations move and the mod switches itself off (by design). This tool finds everything again and writes the one header the mod build takes all game specifics from.

Everything here is read-only on the exe. Nothing is installed, nothing is launched, nothing is written outside the folder you give with `--out`.
Runs on a plain Windows 10/11 machine: `retarget.exe` is a single static exe (built with the bundled llvm-mingw clang, no runtime DLLs); the helper scripts need only Windows PowerShell 5.1.

## Files

| file | what |
|---|---|
| `retarget.exe` (`retarget.c`, `derive.inc`) | the scanner (and the inventory deriver) |
| `inventory.ini` | the inventory: 153 entries, each with kind, reference RVA, features, source files, analysis note and 1-3 independent locator recipes. **Generated** from `seeds.txt` |
| `seeds.txt` | the human-written list of "the mod depends on this" (id, kind, reference RVA, options). The only thing you edit to add an entry |
| `crosscheck.ps1`, `crosscheck-allow.txt` | mechanical check inventory <-> mod sources, both directions |
| `refactor-apply.ps1` | the one-time, audited transformation of the mod sources to `GA_*` macros (already applied to `..\src`) |
| `make-gameaddr-check.ps1` | rebuilds + runs `src\test\gameaddr-check.c`: compile-time proof that the header made from the reference exe equals the old literals |
| `test\run-synth-tests.ps1`, `test\synth.c` | engine tests on synthetic PE files (moved / ambiguous / not found / single recipe / changed constant) |
| `test\run-mutation-tests.ps1` | mutation tests on copies of the reference exe |
| `run-all-tests.ps1` | all of the above in one go |

The reference exe is the game's own `zombies-arent-real.exe` v0.44.0 (SHA-256 above); it is NOT part of this repository. The test scripts take it from `%ZAR_REFERENCE_EXE%` or, when that is not set, from `%ZAR_GAME_COPY%\zombies-arent-real.exe` (see `src\_paths.ps1`; the game copy must then be v0.44.0). Keep an untouched copy: the inventory was derived against it. The older reference (v0.43.1, SHA-256 `E297BC7D...B9A9`) is no longer supported by the mod; the first real update, 0.43.1 to 0.44.0, is recorded in `docs\TODO.md`.

## Retarget procedure after a game update

1. **Archive the new exe.** Copy it (read-only copy, never touch the Steam folder) to `stage<N>\reference\zombies-arent-real-<version>.exe` and record its SHA-256.
2. **Run the tool.**
   ```
   retarget\retarget.exe <new exe> --inventory retarget\inventory.ini --out out\<version> --label <version>
   ```
   It takes about half a second. Exit code 0 = everything resolved and nothing needs review; 2 = read `report.md`. Outputs in the `--out` folder:
   `report.md` / `report.txt` (summary, totals by kind, "What to do next", semantic checks, table of all entries), `results.csv` (machine-readable), `gameaddr.generated.h` (the build input), `spans.csv` (with `--spans`).
3. **Read `report.md` top to bottom.** Statuses per entry:
   * `FOUND-SAME` - same RVA as the reference. `FOUND-MOVED` - found at a new RVA (old -> new in the table). Both are usable; the header has the new value.
   * `AMBIGUOUS (n candidates)` - a recipe matched more than once; the candidates are listed. **Failure** for that entry (the tool never picks one).
   * `NOT-FOUND` - the step of the recipe that failed is named (e.g. `step locfn("link_send") returned 0 candidates`). **Failure.**
   * `DISAGREE` - two recipes found different places. **Failure.**
   * `CHANGED` - a constant (protocol version (11 in v0.44.0), struct size/stride, co-op block size (0xA50 in v0.44.0)) or a footprint differs from the reference.
   * `SINGLE-RECIPE` - found by one recipe only, the other failed: usable but check it by hand. `REVIEW` - a code window moved and its **bytes changed beyond displacements** (the routine's code is different): re-read the routine before accepting it; a window that differs only in displacement/relative bytes (`disp only`) is accepted automatically.
   * Semantic checks (OK / CHANGED / UNKNOWN): enums read from `.odinti` compared member by member (Msg_Kind 26 members, Side, Link_Kind, Link_State, Coop_Op, Coop_Phase, Coop_Hash_Part, Stock_Item 39, Loadout_Item 19, Deploy_Kind, ...), protocol version constant, queue/batch entry size, co-op block size, the pool-block footprint of the swap routine. A changed enum names its differences: `added N=v`, `removed N=v`, `renamed A -> B (=v)`, `value changed N: old -> new`. (On the first real update it over-reported `Deploy_Kind` as four added members; fixed: the old comparison cut the reference list short with `strtok_s`.)
4. **Resolve the entries that need a human.** For each entry the report names the feature, the mod source files and the analysis note that explains how the location was found (`stage5\analysis\per-seat-state.md` pool/lockstep, `stage6\analysis\planning.md` plan, `stage7\analysis\bar-slot.md` bar, `stage10\analysis\cursors.md` cursors, `stage11\analysis\pings.md` pings, `stage12\analysis\steam-transport.md` Steam, `stage15\analysis\ingame-ui.md`, `stage16\analysis\ingame-messages.md` messages, `stage17\analysis\latency-and-messages.md` status line, `stage18\analysis\runtime-role.md` runtime API, `stage19\analysis\overlay.md` overlay, `stage2\ghidra\protocol.md` protocol). Use `retarget --dump <exe> fn|xref|loc|bytes|eval ...` to explore (see "Debug helpers"). Then either fix the recipe (see "Adding an entry": edit `seeds.txt`, re-derive on the REFERENCE exe) or - if the game changed structurally - update the seed and re-derive. A changed enum / constant / window body means the **mod logic** may need work, not just addresses.
5. **Install the header.** If the report is clean (or you accept the listed items), copy `gameaddr.generated.h` to `src\mod\`. It contains `#error` guards: unresolved entries, unreviewed windows or changed semantics stop the build unless you define `GA_ALLOW_UNREVIEWED` (throw-away builds only). It also records the exe SHA-256 and the build label.
6. **Rebuild** with `src\build.ps1 -Out <folder>` (bundled clang). The mod then verifies the windows against the new exe's bytes exactly as before.
7. **Offline tests:** `src\test\run-unit.ps1` (unit + stub harness), `src\test\build-ovl-harness.ps1 -Out <folder>` (render harness), `steamobs-harness`. They do not depend on addresses.
8. **Loopback smoke test** (3 instances in `role = menu`, host + 2 guests via the debug pipe, session forms, clean leave) with `src\smoke-test24.ps1` against a COPY of the game, never the Steam folder.
9. **Battle test** with real co-op (pool3 per seat, bars, cursors, pings, status line, panel overlay) - only a real session proves that unchanged windows still mean the same behaviour.

## How the recipes work (so you can debug a failure)

An entry has up to three recipes; every one must give exactly one result and all must agree. A recipe is an expression over these primitives (all return sets of RVAs):

| primitive | meaning |
|---|---|
| `sig("41 57 ?? ??")` | byte pattern in `.text` (`??` = wildcard; the deriver wildcards RIP-relative displacements and relative branch operands) |
| `in(E, "pat")` | pattern inside the function(s) containing E |
| `fn(E)` | start of the function containing E (`.pdata`, plus synthetic functions for code without unwind info) |
| `locfn("proc", ...)` | function(s) referencing the Odin `Source_Code_Location` of ALL the named procedures (procedure-name strings survive rebuilds) |
| `strfn("text", ...)`, `str("text")`, `strref`, `locref` | same idea with string constants |
| `ref(E)`, `ripat(E)`, `callat(E)`, `callsto(E)`, `callsin(F,T)`, `nth(E,k)`, `retaddr(E)`, `add(E,n)` | follow a RIP-relative reference / call target / n-th call / return address / offset |
| `ptrto(E)` | data pointers to E (string headers) |
| `import("name")` | import slot by imported name |
| `imm(E, off, size)` | an immediate in code (constants) |
| `$ID` | the resolved result of another inventory entry |

Entry kinds: `func`, `hook` (mid-function MinHook address), `site` (return address after a call), `global`, `data` (table / string header), `window` (code bytes the mod hashes: start recipe + length; the tool re-hashes the new bytes and reports FNV + a displacement-masked FNV), `import`, `const` (an immediate in code), `fixed` (a value the tool cannot read, e.g. 152-byte pool blocks, verified indirectly by a `foot`), `foot` (footprint of a routine over data blocks).
Typical recipe pairs: function = unique masked prologue + procedure-name anchor (or caller context); global = RIP operand of an instruction found by a unique pattern + the same through a different function located by procedure name; hook point = unique pattern + pattern inside the function found by procedure name; call-return site = those + "k-th call to X inside function F".

### Debug helpers

```
retarget --dump <exe> stats | fn <rva> | xref <rva> | loc <proc> | findstr <text> | bytes <rva> <n> | instrs <rva> <n> | imports | enum [name] | eval "<expr>" | fnlist
```
(`*` after a byte in `bytes` = wildcarded displacement). In PowerShell 5.1 pass `eval` expressions with `\"` for the inner quotes.

## Adding an entry (the mod gained a feature that depends on a new location)

1. Add a line to `seeds.txt`: `ID|kind|reference RVA|options|features|source files|note` (see the header of that file for the options, e.g. `loc=<odin proc name>` hint, `of=<id>+delta` for windows, `callee=<func id>` for sites, `size=` for constants, `base=` when the code references the item through a neighbouring address, `modsig=` for a byte string the mod scans for).
2. Re-derive on the **reference** exe: `retarget --derive seeds.txt ..\reference\zombies-arent-real-0.44.0.exe --out inventory.ini --label 0.44.0`. Every recipe is validated on the reference; warnings (`derive WARN`) name recipes that were dropped; `derive NOTE ... only one recipe` means the entry will be single-recipe.
3. In the mod source use `GA_<ID>` (and `GA_<ID>_LEN`, `GA_<ID>_FNV` for windows, `GA_<ID>_SIG` for `modsig`) instead of a literal. Re-run `retarget` on the reference exe and copy the new `gameaddr.generated.h` into `src\mod\`.
4. `run-all-tests.ps1` must pass (the cross-check fails if the sources contain an address-like literal that is not in the inventory, or a `GA_` macro is unused). Non-address hex literals go into `crosscheck-allow.txt` with a reason.
5. For a new enum add `ENUM|pkg.Name` to `seeds.txt`.

### Stage 24 addition
The inventory has 153 entries: `G_SHARE_GUEST_VALID` (0x6F212C) and the window `WIN_SHARE_GUEST_REC` (0x343388, 0x29 bytes) were added for the money-sharing switch (the host game's "guest's money is known" byte, `sharesw.h`); `G_PENDING_LOBBY` (0x6C8308, the game's pending-join lobby id for `+connect_lobby`) was added for the Steam mode (seeds.txt line, re-derived on the reference exe, `GA_G_PENDING_LOBBY` in the sources).
The "original sources" cross-check (a stage-21 tree) does not contain it: `crosscheck-allow.txt` has a line `entry:G_PENDING_LOBBY <reason>` for entries added after that tree was written.

### Making the new build the reference (what the port to v0.44.0 did)

The mod supports exactly one build, so after the scan of the new exe has been worked through, the seeds are re-based on it: in `seeds.txt` replace every reference RVA by the new one (the report's tables have them; window geometry such as `of=...;len=...` changes where the code changed), write explicit `r1=..;r2=..` recipes for the entries whose auto-derived recipes are tied to one build (only where each recipe is checked to give exactly the expected RVA on both builds, e.g. with `--dump <exe> eval`; window entries cannot take explicit recipes), then `retarget --derive seeds.txt <new exe> --out inventory.ini --label <version>` (expect no warning), scan the new exe (expect every entry FOUND-SAME), copy `gameaddr.generated.h` to `src\mod\`, and run `retarget\make-gameaddr-check.ps1 -Refreeze` so the pinned values follow. The label (`--label`) is the game version; `derive.inc` writes the game version into the inventory header, so change it there too.

## What is verified / not verified

* Self-test on the reference exe (v0.44.0): 153/153 FOUND-SAME, 124 multi-recipe entries all agree, all semantic checks OK (`run-all-tests.ps1`). The same inventory scanned against the previous build (v0.43.1) gives 7 SAME, 138 MOVED, 3 AMBIGUOUS, 1 DISAGREE, 2 CHANGED constants: window recipes are per build, the others mostly follow.
* Stage 22: the mod built from the refactored sources was **byte-identical** to the stage-21 shipped `zar-coop.dll` / `dbghelp.dll` (deterministic build), so the centralisation provably changed no behaviour (that was for game v0.43.1; mod 22.0 is built for v0.44.0 only).
* **Behaviour on a genuinely recompiled game build:** the first real update (v0.43.1 -> v0.44.0) is recorded in `docs\TODO.md`. The weak spots expected here were the ones that needed hand work: mid-function hook points and call-return sites inside the huge inlined functions (the cursor/ping blocks, the sim tick), recipes anchored on one string literal, and windows whose routine was re-compiled (REVIEW). Whether the mod works on the live game is a separate test (not part of this tool).
* Cannot be checked by this tool (listed in every report): field layouts of the per-side state blocks beyond the swap routine's footprint, the Deploy payload layout, the wire layout of the messages beyond the enum + Hello version compare, Plan/Start text formats, the field order of the 32-byte queue entry (only its size), the sender side of the protocol version, Odin calling-convention/ABI details, runtime behaviour of sokol / D3D11 / Steam.

