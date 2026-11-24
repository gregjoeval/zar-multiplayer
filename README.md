# zar-multiplayer

An unofficial multiplayer mod for the Steam game "Zombies Aren't Real". The game has 2-player co-op; this mod lets up to 7 more players join (one host, up to 7 guests, 8 players), each on their own PC.

It is a runtime-hook mod written in C: a tiny proxy `dbghelp.dll` (the "loader") is placed in the game folder, the game loads it at start-up, and it loads `zar-multiplayer.dll`, which hooks the running game (MinHook is vendored). Nothing in the game's files is modified on disk. Everything is done in a small in-game panel called MULTIPLAYER MOD.

This is a fan project. It is **not made, approved or supported by the game's developer**. You need your **own copy of the game**; no game files are in this repository. Use it at your own risk.

Licence: MIT, see `LICENSE`. It covers this project's own code only and grants no rights in the game. MinHook (in `src\minhook`) is under its own licence (BSD 2-Clause), see `src\minhook\LICENSE.txt`.

## Which game build

The mod is built for exactly one game build: **game v0.44.0** (Steam build 26799228), `zombies-arent-real.exe` with SHA-256

```
EFB7160961D3CFBEE6B29C78228C9E54F18AE40966B08EDB12BCEE6A5194E3E3
```

It checks the game's code at start-up. On any other build, including v0.43.1 (which mod versions up to 21.1 were built for), it switches itself off for that run (the game then starts as a normal solo game). `retarget\` is a tool for finding the needed locations again after a game update; it was used for the update from v0.43.1 to v0.44.0 (see `docs\TODO.md`).

## Status

Current mod version: 22.0 (development happened in numbered stage folders; this repository starts from the newest one).

* Direct mode (host listens on one TCP port, guests join by address and password): connecting worked once between two PCs. Battles over a real network are not confirmed.
* Steam mode (host with a Steam lobby, guests join by accepting a Steam invite, no port forwarding): built and tested on one PC (offline harness with a fake Steam, real Steam for lobby handling, real game windows against a fake Steam hub). It has **never been tested between two real Steam accounts**.
* The Steam test script and the ranked list of untested assumptions are in `docs\steam-mode.md`.
* Version 22.0 targets game v0.44.0. On one PC it starts, hosts, joins and leaves in that game, in direct mode and over a simulated Steam, and it creates a real Steam lobby (the live test scripts pass). Two short battles have been played on it by hand on one PC, one with two players and one with three: the game's state checks matched throughout, and every player's cursor and ping showed in its own colour on every screen. **No abilities were used in those battles and both were lost within a minute**, so per-player ability pools in use, money sharing and longer play are not confirmed for v0.44.0, and nothing has been played between two PCs. The two results above are from version 21 on game v0.43.1. The remaining port work is listed at the top of `docs\TODO.md`.
* Windows only. The game also runs on macOS since v0.44.0, but the mod does not, and a mod session cannot be joined from a Mac. Mac is not supported at present; ways to support it are still being looked into.
* Expect bugs. Open items are in `docs\TODO.md`.

## Security and trust

Read this before you host or join. In plain words:

* **Direct mode sends the password and all game traffic unencrypted.** The password keeps strangers out of your session; it does not stop someone who can watch the network between you and your friends. Do not reuse a password you use anywhere else.
* **Use the generated password.** The panel makes a long random one; a short hand-picked one can be guessed over time by someone who can reach your port.
* **Everyone you let in is trusted like the game's own co-op partner.** A guest's commands go to the game unchanged, exactly as the partner's would; the mod cannot tell a good command from a bad one. Only play with people you would trust in the game's own co-op.
* **Steam mode: with the default friends-only lobby, any Steam friend of the host can join without an invite.** Setting steam_lobby = invite in zar.ini restricts the lobby to invited players. (The default is unchanged in this version.)
* **A broken Steam connection ends the session** for that player; they need a new invite to come back.
* The mod's log files never contain the password, Steam IDs or full file paths (the game's exe name only); guest addresses are shown as per-run tokens (addr#1, ...), your own loop-back address as `loopback`, unless debug = 1. A `+connect_lobby` value on the command line is never logged.
* **The password is stored in plain text in `mods\zar-multiplayer\zar.ini`** (the panel remembers the last one). When you ask someone for help, send only the `logs` folder, never the whole mod folder and never `zar.ini`.
* The release build (what players get) contains no development switches: they are compiled in only with `src\build.ps1 -Dev`.

## Folder map

| folder | what |
|---|---|
| `src\loader` | the proxy `dbghelp.dll` loader (no C runtime) |
| `src\mod` | the mod (`zarhook.c` and headers); `gameaddr.generated.h` holds the game-specific addresses |
| `src\minhook` | MinHook 1.3.4 (vendored, with its licence): the 14 files here are byte-identical to the same files in the v1.3.4 source archive (SHA-256 `172708123daa0c98d20d3a980b16a50be14af243dc95dee6f79c24193ad010e4`); the archive's build projects, CMake files and README are not included |
| `src\test` | offline tests and harnesses (no game, no network) |
| `src\build.ps1` | builds the two DLLs: the release build (default, `out\build`) or, with `-Dev`, the development build (`out\build-dev`, see below) |
| `src\zar.ini.example` | all settings with comments |
| `src\_paths.ps1` | where the tools and the game copy are (see below) |
| `src\install-dev.ps1`, `run-*.ps1`, `live-*.ps1`, `smoke-test24.ps1` | development helpers that start the game from a COPY of the game folder (not needed to build); `live-test-direct.ps1` is the live test of direct mode (the host's one public port), `live-test-fallbacks.ps1` the fall-backs and in-game notices (version differs, panel off, messages), `live-test24.ps1` the Steam logging / loader test, `live-fake24.ps1` Steam mode against a fake Steam |
| `package\` | `make-package.ps1` and the texts for the player zip |
| `retarget\` | the retarget tool for new game builds, its inventory and its tests |
| `docs\` | `steam-mode.md`, `TODO.md`; `history\` holds the design notes of earlier stages |
| `scripts\get-tools.ps1` | downloads the build tools; every archive is checked against a SHA-256 written into the script and is not unpacked on a mismatch |

Not in the repository (git-ignored): `tools\`, `game-copy\`, `out\`, `dist\`, `logs\`, `capture\`, `gc\`, and all built files.

## Build

Needs Windows with PowerShell 5.1 and llvm-mingw (clang). Nothing is installed system-wide.

1. Get the tools: `powershell -File scripts\get-tools.ps1` (downloads portable tools, including llvm-mingw, into `tools\`; it also fetches other tools that only the reverse-engineering work needs, so you may prefer to unpack llvm-mingw 20261104 ucrt x86_64 yourself into `tools\llvm-mingw\llvm-mingw-20261104-ucrt-x86_64`).
2. Build: `powershell -File src\build.ps1 -Cc tools\llvm-mingw\llvm-mingw-20261104-ucrt-x86_64\bin\x86_64-w64-mingw32-clang.exe -Out out\build`

The result is `dbghelp.dll` and `zar-multiplayer.dll` in `out\build`: the **release build**, which is what players get. It contains none of the development switches (`ZAR_TEST_CONTROL` debug pipe, `ZAR_STEAM_FAKE`, `ZAR_FORCE_*`, `ZAR_PANEL_PORT`, ...). The **development build** (`src\build.ps1 -Cc <clang> -Dev`, default output `out\build-dev`) adds `-DZAR_DEV` and with it those switches; the live tests need it and use it. The loader is identical in both. The build is deterministic (no paths, no timestamps in the files); with the llvm-mingw version above the expected SHA-256 values are:

```
dbghelp.dll          ADD0C1114B48340D71A1CB4218120A6B9FC7ECF79ED74DFFD88C2EA870D8AE57   (both builds)
zar-multiplayer.dll  DEFCE63E3216C5B216D4C8F5CCF963CAEF6CE3495EF056E1ED645ACB15C19C9B   (release, out\build)
zar-multiplayer.dll  AF876E75708DB48450D703760ADE6002B766CF8F495FC92C7D23EFD21D76009F   (development, out\build-dev)
```

Paths: the scripts look for the tools in the folder named by the environment variable `ZAR_TOOLS` (default `<repo>\tools`) and for a copy of the game folder in `ZAR_GAME_COPY` (default `<repo>\game-copy`). Always use a copy of the game for development, never your Steam install.

## Offline tests

No game, no Steam and no network are used.

* `src\test\run-unit.ps1`: unit tests of the relay, session, pool, panel and Steam-mode logic, plus the loop-back stub harness. The relay passthrough tests read a captured game session log that is not in this repository (it is game traffic); pass it with `-CaptureLog <path>` or `ZAR_CAPTURE_LOG`. Without it the capture-dependent checks fail (24 failures in `tests_merge.inc` and `tests_bar7.inc`); with it, every check passes.
* `src\test\build-steamnet-harness.ps1`: the Steam-mode tunnel and session logic over a fake Steam.
* `src\test\build-ovl-harness.ps1`: renders the panel offscreen.
* `retarget\run-all-tests.ps1`: the retarget tool's own tests (needs `retarget.exe` built from `retarget.c` and the v0.44.0 game exe).

The live tests (`live-test-direct.ps1`, `live-test-fallbacks.ps1`, `live-test24.ps1`, `live-fake24.ps1`, `smoke-test24.ps1`, `live-test-release.ps1`, `live-test-interop.ps1`) start real game windows from a copy of the game folder and need your own game; they are not part of the offline tests. All of them except `live-test-release.ps1` run against the **development build** (`src\build.ps1 -Dev`, `out\build-dev`), because they drive the mod through its debug pipe. `live-test-release.ps1` runs the **release build** (`out\build`) with settings from `zar.ini` only: one instance with `role = menu` (ready lines, no listener, no debug pipe, development environment variables ignored) and one with `role = off` (inert), plus a string scan of the DLL. `live-test-interop.ps1` joins a 21.0 and a 21.1 instance in direct mode in both directions (needs the 21.0 zip, `-OldZip`; password check, roster of 2, clean leave). `live-test24.ps1` needs the real Steam client running and creates one empty lobby on that account for a moment (no invite, no foreign lobby is joined unless `-WithForeignLobbyJoin`). `live-test-direct.ps1` exercises direct mode end to end (one public port, password check, junk / flood / old-version peers, up to 5 players, start-time roles); add `-LoopbackOnly` to keep every listener on 127.0.0.1 (no Windows Firewall question; the three checks that need a 0.0.0.0 listener are then skipped). `live-test-fallbacks.ps1` is always loop-back only: forced "game version differs" (message box, marker), panel off / failed (`ZAR_OVERLAY=0`, `ZAR_FORCE_OVERLAY_FAIL`), the join / leave notices and roster summary against the real game, `messages = 0`, the wrong-password notice.

## Install and remove (for players)

Taken from the texts in `package\template\`; `package\make-package.ps1` builds the zip.

Install (everybody who plays):

1. In Steam: right-click the game, Manage, Browse local files. That opens the game folder (the one with `zombies-arent-real.exe`).
2. Drag everything from the zip (`dbghelp.dll`, the folder `mods`, the text file) into that folder. If Windows asks to replace an existing `dbghelp.dll`, choose not to replace: another mod or tool is using it.
3. Start the game from Steam. A button MULTIPLAYER MOD appears at the top left of the start menu (or press Ctrl+Shift+O).

Everyone in a session needs the same game version and the same mod version. The mod works in your real game folder and uses your real saves; copy your save folder (`steam_cloud` in the game folder) somewhere safe before trying it.

Switch off: in `mods\zar-multiplayer\zar.ini` set `role = off`, or create an empty file named `DISABLED` in `mods\zar-multiplayer`.

Remove: close the game, double-click `mods\zar-multiplayer\Remove.cmd` (it deletes `dbghelp.dll` only if it is this mod's loader), then delete the folder `mods\zar-multiplayer`. If you opened a router port or firewall rule for the mod, close it yourself.

See `package\template\README.txt` and `WHAT-IT-DOES.txt` for hosting, joining, the password, the Steam mode and the logs.

## AI assistance

Built with help from [Claude Code](https://claude.com/claude-code). All code is
human-reviewed.
