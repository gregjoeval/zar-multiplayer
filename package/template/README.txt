ZOMBIES AREN'T REAL - MULTIPLAYER MOD  (version @@MODVER@@)
=====================================================

WHAT THIS IS
The game has 2-player co-op. This mod lets up to 7 more players join: one host and
up to 7 guests (8 players), each on their own PC, each with their own loadout and
their own battle-ability pool. You do everything inside the game, in a small panel
called MULTIPLAYER MOD. You do not edit any file and you do not need a command window.

It is an UNOFFICIAL fan project made by a player for friends. It is not made,
approved or supported by the game's developers. You need your own copy of the game.
Use it at your OWN RISK and only with friends who each own the game. It is a test
version: expect bugs.
It works in your REAL game folder, so it uses your REAL saves and Steam Cloud, like
normal play. Copy your save folder (steam_cloud inside the game folder) somewhere
safe before you try it.


INSTALL  (once, everybody)
1. In Steam: right-click the game > Manage > Browse local files. That opens the game
   folder (the one with zombies-arent-real.exe). Keep it open.
2. Open zar-multiplayer-v22.0.zip and drag EVERYTHING inside it (the file dbghelp.dll, the
   folder "mods" and the text file) into that game folder.
   If Windows asks whether to REPLACE a file named dbghelp.dll, choose Cancel / "Don't
   replace": it means another mod or tool is already installed there. (If it is an
   older version of THIS mod, replacing is the update.)
3. Start the game from Steam. On the start menu you will see a small button in the
   top-left corner of the window:  MULTIPLAYER MOD.  Click it, or press  Ctrl+Shift+O.
   (menu_key in mods\zar-multiplayer\zar.ini changes the hotkey; "menu_key = off" removes it.)

Everyone in a session needs the same game version AND mod version 22. Update the mod on
every PC. Versions 19 and earlier cannot join a version 22 host and cannot be joined by it.
Version 22 is built for game version 0.44.0 only (mod version 21 was for game version 0.43.1,
which Steam no longer offers).

UPGRADING
From version 20: unzip over it, as in the install steps and answer Replace for the mod's files. The
zip's zar.ini replaces yours (the saved address and password are lost: the panel asks again).
From version 19 or earlier: the mod has a new name and a new folder. Unzipping version 22
over version 19 replaces dbghelp.dll, so the old folder mods\zar-coop is no longer used: delete
it. Your old settings are not carried over (the panel will ask for the address and password again).


NEW IN VERSION 21: STEAM MODE  (new, NOT yet tested between two real PCs - please tell us how it went)
You can now host and join through Steam, with no router port and no address to type. Everything
above (HOST A GAME / JOIN A GAME with an address and a password) is unchanged and works as before.
HOST WITH STEAM: open MULTIPLAYER MOD > HOST WITH STEAM. The mod opens a Steam lobby (friends only,
up to 8 players) and the Steam invite dialog: pick your friends there. The panel then says
"Steam: lobby open, N players" and has an INVITE FRIENDS button that opens the dialog again.
There is no password. IMPORTANT: with the default (friends only) lobby ANY Steam friend of yours can join
without an invite, as soon as the lobby is open. If you want only the people you invited, put
  steam_lobby = invite
in zar.ini (mods\zar-multiplayer) before you start the game. Nothing listens on your network
for this; the mod carries the multiplayer connection over Steam.
JOIN THROUGH STEAM: just accept the Steam invite your friend sends you (in the Steam chat or the
overlay) while the game is running on the start menu. The panel shows what is happening (joining
the lobby, connecting) and then the players. You do not type anything.
Everybody needs the same mod version (22), and Steam running with the overlay on for this game
(the invite dialog is the overlay). If the Steam overlay is off, the panel says so.
If you accept a Steam invite that is NOT for a mod session (the game's own 2-player co-op
invite), the mod does not touch it: it reaches the game like before (it can take up to 3 seconds).
If the Steam connection of a player breaks, that player's session ends; to come back they need a new
invite. steam = 0 in zar.ini switches the Steam mode off completely.


HOST A GAME  (the person who starts the session)
1. Open MULTIPLAYER MOD > HOST A GAME.
2. A password is already filled in (NEW makes another one, SHOW lets you read it).
   Press START HOSTING. Windows may show its firewall prompt the first time: allowing or
   refusing it is YOUR decision as the host.
3. Tell your friends YOUR ADDRESS and the password (COPY puts the password on the
   clipboard). The panel does not look up your address for you:
   - same home network: your PC's local address (for example 192.168.1.20);
   - over the internet: your public IP address, and you must forward ONE TCP port on
     your router to your PC: port 27015. Just that one port (TCP), nothing else;
   - or use a virtual private network program that you and your friends already use.
4. The panel shows the password, the port to forward, and the players (number,
   colour, name, ping). Wait until your friends are in, then play as usual
   (loadout, READY, start). Close the panel with Esc, the X, or the hotkey; reopen it
   any time. STOP HOSTING ends the session for everybody.
To test alone: start a second game window and join 127.0.0.1 with the password.

JOIN A GAME  (your friends)
1. Open MULTIPLAYER MOD > JOIN A GAME.
2. Type or paste the host's address and the password (PASTE button or Ctrl+V).
3. Press JOIN. When you are in, the panel shows the players. LEAVE gets you out.
4. If it fails, the panel says why in plain words (wrong password, host not reachable,
   host is full, different version) and keeps what you typed so you can try again.
The host starts hosting FIRST, then the guests join. Hosting and joining work from the
start menu; during planning or a battle the panel can still be opened to see the
players or to LEAVE / STOP HOSTING.

THE PASSWORD
It is a door lock for your session, not encryption: it keeps strangers out but is sent
as plain text (so are all the game's data in a direct session), so do not reuse a password you use
anywhere else. Use the password the panel makes for you: a short one you pick yourself can be guessed
over time. Everybody you let in is trusted like the game's own co-op partner: their commands go to
the game unchanged. The password is shown only when
you press SHOW, it is never written to the mod's logs, and it goes to the clipboard only
when YOU press COPY. The mod remembers the last address and password you used in
mods\zar-multiplayer\zar.ini to fill in the panel next time. That password is stored there as plain
text: when you ask someone for help, send only the logs folder (or one log file), never the whole
mod folder and never zar.ini.

LEADERBOARDS
Scores from a session the mod changed (more than one guest, or the extra features
in use) are not uploaded to the Steam leaderboards. The panel says so. Normal play
without the mod's session is not affected.


THE STEAM LOG
While the mod is on, it also writes a log of what the game and Steam do, in
mods\zar-multiplayer\logs\zar-steam-observe-<number>.log (next to the mod's own
zar-multiplayer-<number>.log). It is useful when you play through the game's own "Invite
Friend" and something goes wrong: send that file to whoever helps you.
It only watches: it does not change what the game or Steam do. It contains no Steam IDs
(only per-run labels like user#1), no names (only their length), no addresses, no
passwords. Old logs are deleted automatically (at most 12 files / 40 MB of each kind).
To stop it: set  steamlog = 0  in mods\zar-multiplayer\zar.ini and start the game again.
Everything the Steam mode does is also written to zar-multiplayer-<number>.log as lines that start
with STEAMNET (lobby created, who joined, streams opened and closed, send problems, why a Steam session
failed). They contain the same kind of per-run labels, never a name, an ID or the session key.


SWITCH THE MOD OFF
Either of these makes the game behave exactly as if the mod were not there:
  - open mods\zar-multiplayer\zar.ini with Notepad and change the line to   role = off
    (and back to   role = menu   to switch it on again);
  - or create an empty file named   DISABLED   in the folder mods\zar-multiplayer
    (delete the file to switch it on again).
Then start the game again. Only the panel can be turned off alone: overlay = 0.

REMOVE THE MOD
1. Close the game (also in Steam).
2. Double-click mods\zar-multiplayer\Remove.cmd. It deletes dbghelp.dll from the game folder, but
   only if that file really is this mod's loader (it leaves any other dbghelp.dll alone),
   and the note zar-multiplayer-READ-ME-FIRST.txt.
3. Delete the folder mods\zar-multiplayer yourself. Your game files and saves are not touched.
If you opened a router port or a firewall rule for the mod, close it yourself.


IF THE PANEL DOES NOT SHOW
- Open mods\zar-multiplayer\zar.ini: the line must say  role = menu  (and not overlay = 0).
- If a game update changed the game's code, the mod notices, switches itself off for that
  run (the game starts as a normal solo game) and shows ONE message box. You then need an
  updated mod from the person who gave you this one.
- The Steam overlay or another program that draws over the game can get in the way of the
  panel. If the button is missing, tell the person who gave you the mod.
Everything the mod does is written to mods\zar-multiplayer\logs\ (short lines). Send the newest
zar-multiplayer-<number>.log when asking for help. The log has no password, no Steam ID, no full file
path and no lobby id; other players' network addresses are shown as tokens (addr#1 ...) unless you set
debug = 1 in zar.ini (then the real addresses are written, and very detailed lines: look before you send it).


WHAT IS IN THE FOLDER mods\zar-multiplayer
  zar-multiplayer.dll       the mod
  zar.ini            your settings (all options with comments: zar.ini.example)
  Remove.cmd         removes the loader (see above)
  README.txt         this file         WHAT-IT-DOES.txt  what the mod does, technically
  version.txt        version number and SHA-256 hashes of the files
  dist-manifest.txt  the list of files in the zip
  src\               the complete source code, and build.ps1 to rebuild the two DLLs
  logs\              created when the game runs
The game version this mod was built for is 0.44.0; its zombies-arent-real.exe has the SHA-256
  @@EXE_SHA256@@
On any other game version the mod switches itself off.