# In-game panel (stage 19, mod 17.0): what was verified, what was chosen

Evidence: `dis-event-0x448F70.txt`, `dis-callevent-0x4BBAA0.txt`, `dis-mainloop.txt` (llvm-objdump of game-copy exe, SHA-256 E297BC7D...B9A9), live logs in `..\logs\live\`, pictures in `..\logs\harness\` and `..\logs\live\`.

## Stage 15 claims re-verified (part D)
| claim | result |
|---|---|
| swap chain pointer at RVA 0x6F0E08; Present = vtbl[8] called at 0x4BD191 and 0x4BC23B | TRUE (main loop 0x4BD187: `mov rcx,[0x6f0e08]; mov rax,[rcx]; call [rax+0x40]`; same shape at 0x4BC231/0x4BC23B). Confirmed live: `GetDesc` agrees with the game's own HWND (0x6F0B50) and size globals (0x6F0884/88). Format 87 (B8G8R8A8_UNORM), no MSAA. |
| ResizeBuffers = vtbl[13] at 0x4BD1F6 after releasing the render target | TRUE (`call [rax+0x68]`, format 0x57). Not hooked: nothing of ours is held across frames. |
| device 0x6F0D80, context 0x6F0D88 | not used: the overlay asks the swap chain (`GetDevice`) and the device (`GetImmediateContext`). |
| "all input goes through the sokol event callback at 0x448F70 and 'consumed' is its bool return" | PARTLY WRONG. 0x448F70 is the sokol `event_cb` (pointer stored at 0x6F0698, called from `_sapp_call_event` 0x4BBAA0 with RCX = event struct) and it returns VOID. There is no bool. "Consumed" is simply: our hook does not call the original. The callback either queues the 0x110-byte event (flag 0x6D7DAC) or calls the handler chain 0x4490F0 directly. The bool-returning handlers are further down the chain. |
| event layout | sokol layout confirmed by the fill code at 0x4BBAA0: type +8, key +0xC, char +0x10, repeat +0x14, modifiers +0x18 (shift 1, ctrl 2, alt 4), mouse button +0x1C, mouse x/y +0x20/+0x24, window size +0x100/+0x104, framebuffer size +0x108/+0x10C. Live: key code 257 = Enter. |
| mouse coordinates "window pixels, game applies a UI scale / DPI factor" | LIVE FINDING: on this 200 % display the event's mouse position is in CLIENT pixels (a posted WM_MOUSEMOVE at 700,300 arrives as 700.0,300.0) while window_width is logical (1280x800) and framebuffer_width physical (2560x1600). The overlay maps mouse -> back buffer by (back buffer size / client rect size) = 1.0. The window size fields of the event must NOT be used for the mapping. |
| game subclasses its WndProc | not needed; the callback route works, no second subclass was added. |
| no clipboard API in the exe | TRUE; the mod uses user32 OpenClipboard / SetClipboardData / GetClipboardData itself, only on Copy / Paste. |
| embedded 8x8 font | not used: GDI rasterises Segoe UI (fallbacks Arial, Verdana, Tahoma, Consolas, Courier New, system default) at three sizes into an R8 atlas at start (and on a size class change). |
| game UI scale / DPI mapping "not determined" | the panel does its own scale: fb height / 800 clamped 0.75..2.5 (also limited by width / 1100). It does not follow the game's ui_scale setting. |
| Present flip / DXGI present flags | `flags & DXGI_PRESENT_TEST` is skipped by the hook. |

## Hooks chosen
* **Input**: MinHook on 0x448F70 (entry `sub rsp,0x1b8`, 7 bytes; code window 0x170 bytes FNV-verified, `_sapp_call_event` window FNV-verified, and at run time the slot 0x6F0698 must hold exactly that address). Reason: single choke point for key, char and mouse; same thread as the frame; no WndProc subclass.
* **Draw**: a data write into the swap chain's vtable slot 8 (Present), done from the main-thread frame hook as soon as 0x6F0E08 is non-null and verified. Reason: it covers both Present call sites, it is not a code patch, and it chains with anything that patched dxgi's Present code (Steam overlay) because the original pointer is called. Draw is BEFORE the original Present, after the game's frame callback.
* The frame hook of stage 16/18 (free_all call site 0x3A2327) pumps the overlay once per frame (lazy install, debug-pipe requests, publication).

## State, resize, loss
* `ovg_draw` saves and restores IA (layout, topology, VB0, IB), VS (+CB0), PS (+SRV0, sampler0), GS/HS/DS shader bindings, RS state, ALL viewports and scissors, OM (8 RTVs + DSV, blend state/factor/mask, depth-stencil state/ref). Harness: bit-for-bit equal after the draw, also with a hostile pre-set pipeline.
* Each visible frame: `GetBuffer(0)` -> RTV -> draw -> release both before the real Present. No back-buffer reference is cached, so ResizeBuffers / fullscreen switches cannot be blocked by us; the harness checks the render target's reference count before/after.
* Back buffer formats: B8G8R8A8 / R8G8B8A8 / R10G10B10A2 / BGRX direct, *_SRGB and R16G16B16A16_FLOAT with colours converted to linear; anything else, and MSAA, disables the overlay (title tag + fallback).
* Device loss: `GetDeviceRemovedReason` each visible frame; a changed device pointer rebuilds the renderer; a removed device disables the overlay. Simulated in the harness (released renderer refuses to draw, new device rebuilds, forced shader failure leaves nothing).
* All hook bodies run under SEH guards (noinline bodies, as in curhook.h); any fault -> overlay off for the session, game continues.

## Hotkey
Default `Ctrl+Shift+O` (menu_key). The game's default binds (settings.ini: W A S D Q E B F G Z X R C V T 1-7, Tab, Space, ` , F1-F11, Shift+Q/T/Z/F, Ctrl+Z; reserved Esc/Enter/Backspace/Ctrl+Space/Ctrl+M) do not use it. Bare letters and Alt combinations are refused by the parser.
