# SEH guards (`__try / __except`) in zar-coop 13.0 - what they really catch with this toolchain

Toolchain: llvm-mingw clang (x86_64-w64-mingw32, ucrt), `-O2 -fms-extensions`. Test program: `seh-test.c` (this folder), run at -O2 and -O0, identical results.

## Claim of the earlier agent: verified, with one refinement

| variant (all `__try { ... } __except (1)`, faulting load = `*(volatile int *)0x10`) | result |
|---|---|
| 1 load, then a call | process crashes (0xC0000005), NOT caught |
| 2 a call, then the load | process crashes, NOT caught |
| 3 call, load, call | caught |
| 4 call, then load (value used afterwards) | process crashes |
| 5 load only | process crashes |
| 6 load inside a called `noinline` function | caught |

The compiler's SEH scope table covers the span from the first call (invoke) to the last call of the block. A faulting access that is
before the first call, after the last call, or in a block with no call at all is NOT covered; accesses between two calls are, and
anything inside a called (non-inlined) function is. A `static` function called once is normally INLINED at -O2, so "wrapped in a function" is not enough: the callee must be
`noinline` (or the compiler must happen to keep it as a call).

## What was changed (stage 14) - mechanical only: the unchanged body moved into a `noinline` function, the `__try` stays in a thin wrapper

| where (file:line in stage14\src\mod) | guard protects | change |
|---|---|---|
| curhook.h:134 `cur_c_entry` (draw-entry hook, hot: every frame) | reads of game globals at fixed RVAs, `S->nat` colour cells, ctx stack slot | body -> `cur_c_entry_body` (noinline) |
| curhook.h:169 `cur_c_exit` (draw-exit hook, hot) | `cur_nat_write` / `cur_subst` writes into the game's cursor state | body -> `cur_c_exit_body` |
| curhook.h:190 `cur_c_ping` (ping colour hook, hot; reads `r15` from the saved register context) | read of the entry pointer from a hooked register, ping count, colour cells | body -> `cur_c_ping_body` |
| zarhook.c:985 `p3c_swap_pre` (pool swap; reads through `RBX` = a hooked register) | `p3_exec_lookup`: batch array / entry / payload reads | body -> `p3c_swap_pre_body` |
| zarhook.c:986 `p3c_swap_post` | stock-slot reads | body -> `p3c_swap_post_body` |
| zarhook.c:506 `hk_cmd` post-processing | the game's command queue (`q + before*32`, entry fields, `e[8] = side`, key patch) | body -> `hk_cmd_post` |
| zarhook.c:545 `hk_stamp` post-processing | same queue | body -> `hk_stamp_post` |
| zarhook.c:502, 543 reads of queue count / next seq before the original | fixed-RVA reads | `rd_i64` / `rd_u32` (noinline) |
| zarhook.c:565 `apply_guest_menu_off` | writes of the lockstep release tick / hold flag | body -> `apply_guest_menu_off_body` |
| zarhook.c:1439-1441 `hk_start` (bar fix, pool init) | `bar_rd_lv` (loadout levels), `p3_after_start`, `bar_after_start` (reads/writes of the bar and pools) | the three callees marked `noinline` |
| zarhook.c:1446, 1448 `hk_myhash` | pool hash pre/post (pool images in game memory) | bodies -> `hk_myhash_pre` / `hk_myhash_post` |
| zarhook.c:873 `p3_verify`, :1039 `cur_verify`, :1401 `bar_code_ok` | hashing the code windows at fixed RVAs. On a game build with a SMALLER image this read would fault: exactly the "different game version" case | `fnv64` is `noinline` |
| zarhook.c:1042 `cur_verify` range-limit read | one float | `rd_f32` (noinline) |

Evidence: `test\stub-harness.c` (real hook code + MinHook + synthetic game) has a new check (f): the "game memory" is a PAGE_NOACCESS block, so the first
read in the hook body faults; `cur_c_ping`, `cur_c_entry` (site A and B) return normally and switch the cursor feature off (harness: 123805 checks, 0 failures).
Run against the OLD curhook.h the same harness also passed - the old guards were partly effective (accesses between calls) - so the old code was not "always inert", but
it could not be relied on; the new form is covered for every access in the body. The other changes keep the existing tests green (test.exe 17.8 M checks, live runs below).

## Left as is (not game memory, or debug-only, or not mechanical)

| where | why left |
|---|---|
| zarhook.c:312, 348, 366, 395, 406, 1162, 1198 (worker tick, extra-guest input, `hio_send/recv`, `cur_host_pump`, control parser) | operate on the mod's own buffers (relay.h / session.h parsers, fuzzed offline with guard pages: 400 000 frames) not on game memory through a wire pointer; the big functions are normally real calls so most of the body is between calls anyway. Wrapping them would mean touching relay.h structure. If one of them faults the process would crash instead of the relay being bypassed - the same as before for faults outside the call span. |
| zarhook.c:398, 411, 593, 601, 611, 620, 627, 644, 664 (`log_data` around game send/recv buffers) | debug-only (`debug = 1`); read the game's own socket buffer, which the real `send`/`recv` has just used. |
| zarhook.c:759 `scan_signature` | reads the .text section bytes within the section header's own size: cannot leave the image. |
| zarhook.c:1434 `relay_fz_take` | mod's own memory. |
| steamobs_win.h | already uses `ReadProcessMemory` (stage 13), proven by `steamobs-harness.c` H5. |

Not done (would be restructuring): converting the guards on mod-internal parsers, and `VirtualQuery` pre-checks of game pointers (the checks in the hooks already
validate pointers arithmetically against the live arrays before dereferencing, e.g. `cur_c_ping` r15 range, `p3_exec_lookup` batch bounds).
