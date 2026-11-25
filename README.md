# zar-multiplayer

An unofficial mod that raises the Steam game "Zombies Aren't Real" from 2-player co-op to 8 players (one host, up to 7 guests), each on their own PC.

A proxy `dbghelp.dll` (the loader) in the game folder loads `zar-multiplayer.dll`, which hooks the running game (C, MinHook vendored). No game files are modified on disk. Everything is controlled from an in-game panel, MULTIPLAYER MOD.

This is a fan project, **not made, approved or supported by the game's developer**. You need your **own copy of the game**; none of its files are in this repository. Use at your own risk.

Licence: MIT (`LICENSE`), covering this project's code only and granting no rights in the game. MinHook (`src\minhook`) is BSD 2-Clause, see `src\minhook\LICENSE.txt`.

## Game build

Built for exactly one build: **v0.44.0** (Steam build 26799228), `zombies-arent-real.exe`, SHA-256

```
EFB7160961D3CFBEE6B29C78228C9E54F18AE40966B08EDB12BCEE6A5194E3E3
```

On any other build, including v0.43.1 (which mod versions up to 21.1 were built for), the mod switches itself off at start-up and the game runs as a normal solo game. `retarget\` finds the needed locations again after a game update; it was used for the update from v0.43.1 to v0.44.0.

## Status

Mod version 22.0. Expect bugs; open items and the remaining port work are in `docs\TODO.md`.

* **Direct mode** (host listens on one TCP port; guests join by address and password): connected once between two PCs, with version 21 on game v0.43.1. Battles over a real network are unconfirmed.
* **Steam mode** (host opens a Steam lobby; guests accept a Steam invite; no port forwarding): tested on one PC only, **never between two real Steam accounts**. Test script and untested assumptions: `docs\steam-mode.md`.
* **Game v0.44.0**: on one PC, version 22.0 starts, hosts, joins and leaves, and the live test scripts pass. Two short battles were played by hand, with two and with three players: the game's state checks matched throughout, and each player's cursor and ping showed in its own colour on every screen. **No abilities were used and both battles were lost within a minute**, so per-player ability pools in use, money sharing and longer play are unconfirmed.
* **Money sharing**: with three or more players the game's money sharing (Refund All evening out the money) is switched off; with two players it works as in the game.
* **Windows only.** The game also runs on macOS since v0.44.0; the mod does not, and a mod session cannot be joined from a Mac. Ways to support Mac are still being looked into.

## Security and trust

Read before you host or join.

* **Direct mode is unencrypted**, password included. The password keeps strangers out; it does not protect against anyone who can watch the network. Don't reuse a real password.
* **Use the generated password.** A short hand-picked one can be guessed by anyone who can reach your port.
* **Every guest is trusted like the game's own co-op partner.** Their commands reach the game unchanged. Only play with people you trust. One thing is checked: a guest's planning edit cannot remove another player's placements.
* **Steam mode's default friends-only lobby lets any Steam friend of the host join without an invite.** Set `steam_lobby = invite` in `zar.ini` to restrict it.
* **A broken Steam connection ends the session** for that player; they need a new invite.
* **The password is stored in plain text** in `mods\zar-multiplayer\zar.ini`. When asking for help, send only the `logs` folder, never `zar.ini`.
* Logs never contain the password, Steam IDs, full paths or `+connect_lobby` values; guest addresses appear as per-run tokens (`addr#1`, ...) unless `debug = 1`.
* Release builds contain no development switches (those need `src\build.ps1 -Dev`).

## Folder map

| folder | contents |
|---|---|
| `src\loader` | the proxy `dbghelp.dll` (no C runtime) |
| `src\mod` | the mod; `gameaddr.generated.h` holds the game-specific addresses |
| `src\minhook` | MinHook 1.3.4: 14 files byte-identical to the v1.3.4 source archive (SHA-256 `172708123daa0c98d20d3a980b16a50be14af243dc95dee6f79c24193ad010e4`) |
| `src\test` | offline tests and harnesses |
| `src\build.ps1` | builds both DLLs (release, or development with `-Dev`) |
| `src\zar.ini.example` | every setting, with comments |
| `src\_paths.ps1` | tool and game-copy locations |
| `src\*.ps1` (others) | dev helpers and live tests; they run the game from a **copy** of its folder |
| `package\` | `make-package.ps1` and the texts for the player zip |
| `retarget\` | tool for re-finding addresses after a game update, with its inventory and tests |
| `docs\` | `steam-mode.md`, `TODO.md`; `history\` holds earlier stages' design notes |
| `scripts\get-tools.ps1` | downloads build tools, each checked against a pinned SHA-256 |
| `scripts\release.ps1` | builds and checks the player zip; with `-Draft` or `-Publish` creates the GitHub release. Notes come from `docs\releases\v<version>.md` |

Git-ignored: `tools\`, `game-copy\`, `out\`, `dist\`, `logs\`, `capture\`, `gc\` and all built files.

## Build

Needs Windows, PowerShell 5.1 and llvm-mingw (clang). Nothing is installed system-wide.

1. Get the tools: `powershell -File scripts\get-tools.ps1` puts them in `tools\`. It also downloads reverse-engineering tools you don't need to build; alternatively, unpack llvm-mingw 20261104 ucrt x86_64 into `tools\llvm-mingw\llvm-mingw-20261104-ucrt-x86_64` yourself.
2. Build: `powershell -File src\build.ps1 -Cc tools\llvm-mingw\llvm-mingw-20261104-ucrt-x86_64\bin\x86_64-w64-mingw32-clang.exe -Out out\build`

This produces the **release build** (`dbghelp.dll` and `zar-multiplayer.dll` in `out\build`), which is what players get. Add `-Dev` for the **development build** (`out\build-dev`). It defines `ZAR_DEV`, which enables the debug pipe (`ZAR_TEST_CONTROL`), `ZAR_STEAM_FAKE`, `ZAR_FORCE_*`, `ZAR_PANEL_PORT` and similar switches. The loader is the same in both. Builds are deterministic; with the llvm-mingw version above:

```
dbghelp.dll          ADD0C1114B48340D71A1CB4218120A6B9FC7ECF79ED74DFFD88C2EA870D8AE57   (both builds)
zar-multiplayer.dll  9C119AC841E1B5A11325F0FC99D204CE3D991C310A8ECD23E0E8CD7460394C22   (release)
zar-multiplayer.dll  166BEA6D4B5B978FA4F5F699334E9CFCCAF403E8FEF389A70A31DF8A5C91C530   (development)
```

Scripts find the tools via `ZAR_TOOLS` (default `<repo>\tools`) and a game copy via `ZAR_GAME_COPY` (default `<repo>\game-copy`). Develop against a copy, never your Steam install.

## Tests

**Offline** (no game, Steam or network):

* `src\test\run-unit.ps1`: unit tests (relay, session, pool, panel, Steam mode) and the loop-back stub harness. The relay passthrough tests need a captured game session log that is not in the repo; pass it with `-CaptureLog <path>` or `ZAR_CAPTURE_LOG`. Without it, 24 checks in `tests_merge.inc` and `tests_bar7.inc` fail.
* `src\test\build-steamnet-harness.ps1`: Steam-mode tunnel and session over a fake Steam.
* `src\test\build-ovl-harness.ps1`: renders the panel offscreen.
* `retarget\run-all-tests.ps1`: retarget tests (needs `retarget.exe` and the v0.44.0 exe).

**Live**: these start real game windows from a game copy. All use the development build except `live-test-release.ps1`.

| script | covers |
|---|---|
| `live-test-direct.ps1` | direct mode end to end: one public port, password, junk / flood / old-version peers, up to 5 players, start-time roles. `-LoopbackOnly` avoids the firewall prompt (skips 3 checks) |
| `live-test-fallbacks.ps1` | loop-back only: "game version differs", panel off / failed, join / leave notices, `messages = 0`, wrong-password notice |
| `live-test24.ps1` | Steam logging and loader; needs real Steam and briefly creates one empty lobby (joins a foreign lobby only with `-WithForeignLobbyJoin`) |
| `live-fake24.ps1` | Steam mode against a fake Steam hub |
| `smoke-test24.ps1` | direct host + 2 guests, loop-back |
| `live-test-release.ps1` | release build: `role = menu` (no listener, no debug pipe, dev env vars ignored), `role = off`, and a string scan of the DLL |
| `live-test-interop.ps1` | 21.0 ↔ 21.1 in direct mode, both directions (needs the 21.0 zip via `-OldZip`) |

## Install and remove (players)

From `package\template\`, which `package\make-package.ps1` turns into the player zip.

**Install** (everyone who plays):

1. In Steam: right-click the game > Manage > Browse local files.
2. Copy everything from the zip (`dbghelp.dll`, the `mods` folder, the text file) into that folder. If Windows offers to replace an existing `dbghelp.dll`, don't: another mod or tool uses it.
3. Start the game from Steam. Click MULTIPLAYER MOD at the top left of the start menu, or press Ctrl+Shift+O.

Everyone in a session needs the same game and mod version. The mod uses your real saves, so back up `steam_cloud` in the game folder first.

**Switch off:** set `role = off` in `mods\zar-multiplayer\zar.ini`, or create an empty file `DISABLED` in `mods\zar-multiplayer`.

**Remove:** close the game, run `mods\zar-multiplayer\Remove.cmd` (it deletes `dbghelp.dll` only if it is this mod's loader), then delete `mods\zar-multiplayer`. Close any router port or firewall rule you opened.

Hosting, joining, passwords, Steam mode and logs: `package\template\README.txt` and `WHAT-IT-DOES.txt`.

## AI assistance

Built with help from [Claude Code](https://claude.com/claude-code). All code is human-reviewed.
