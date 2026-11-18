ZOMBIES AREN'T REAL - CO-OP MOD (private test package)
=======================================================

WHAT THIS IS
The game has 2-player co-op. This experiment lets up to 7 extra players join
(8 in total): one host and up to 7 guests, each on their own PC.

It is an UNOFFICIAL fan experiment, made by a player for friends. It is not
made, approved or supported by the game's developers. The game's license
(EULA) only allows configuration mods; whether this counts is not for us to
decide. Use it at your OWN RISK, and only with friends who each own the game.
It is a test version: expect bugs, and do not use it with anything you
cannot afford to lose.

WHAT YOU NEED
- Windows 10 or 11 (nothing else to install; it uses the PowerShell that is
  already part of Windows).
- Your own copy of the game on Steam, and Steam installed.
- The SAME game version as the host. Everybody must have the same Steam
  update. The installer checks this and stops if your version differs.
  (Expected version fingerprint, SHA-256 of zombies-arent-real.exe:
   @@EXE_SHA256@@ )
- About 700 MB of free disk space for your separate game copy.
- The host needs a way for friends to reach their PC (see NETWORK).

HOW IT WORKS (in one paragraph)
The installer makes a SEPARATE COPY of the game in a folder you choose, and
puts the mod file (dbghelp.dll, a small helper the game loads) next to it. You
play from that copy using Play.cmd. Your real Steam game is never changed and
keeps working normally when you launch it from Steam.

INSTALL
1. Extract the whole zip into a normal folder (for example on your Desktop).
   Do not run things from inside the zip.
2. Double-click Install.cmd. A window opens and asks a few questions:
   - It finds the game in your Steam library (or asks for the folder: in
     Steam right-click the game > Manage > Browse local files).
   - Where to put the copy (the default, a "game" folder in this package
     folder, is fine). It refuses folders inside Steam or Program Files.
   - Host or guest? (see below)
3. Wait while it copies (about a minute). It only READS from Steam.
If Windows shows "Windows protected your PC", read SECURITY below first.

SAVES: the copy has its own save/progress folder (steam_cloud inside the
copy). Steam's cloud sync only looks at the real install, so progress in the
copy and in your real game are separate. Your existing progress is copied
once at install time; after that they go their own ways.

HOW TO HOST
1. Install, answer "host". Say whether friends join from OTHER computers. If
   yes, the installer makes a random KEY (a shared password) and shows it.
   (The key is only a basic door lock. It is NOT encryption: anyone watching
   the network could read it. Share it only with people you trust.)
2. Tell each friend:
   - YOUR ADDRESS: the IP address they should connect to. On the same home
     network use the "IPv4 Address" shown by typing ipconfig in a Command
     Prompt. Over the internet use your public IP (search "what is my IP"),
     or the address your virtual-LAN tool gives you (see NETWORK).
   - THE KEY shown by the installer.
   - WHO JOINS FIRST. The first friend to join picks "first guest = yes";
     every later friend picks "no". Details in HOST-CHECKLIST.txt.
3. Start Play.cmd FIRST, before any friend does. Go to the co-op menu as you
   normally would and wait for your friends.
4. Everyone picks a loadout and presses READY. You start the battle.

HOW TO JOIN
1. Install, answer "join". Enter the host's address (without a port number),
   the key, and whether you are the first friend to join.
2. When the host says the game is waiting, double-click Play.cmd. Join order
   matters: the first guest joins first, the others after.
   (The window prints exactly what it started. After a few seconds it checks
   that the game really runs from your copy.)
3. If you typed something wrong, edit zar.ini in your game copy folder with
   Notepad, or just run Install.cmd again.

WHAT WORKS, WHAT DOES NOT YET
- Each player has their own loadout and their own ability pool.
- Things guests place during the planning phase belong to one shared "guest"
  seat (the game only has one guest seat). Guests can edit each other's
  placements.
- Whenever one player opens their menu or pause screen, it shows up for
  everybody.
- The game runs in lockstep: a slow or frozen PC slows down or stalls
  EVERYONE. Close other heavy programs.
- If you join in the middle of a battle you are a spectator until the next
  planning phase.
- Names: other players show as "Guest 2", "Guest 3", etc. if the game has no
  name for them.
- This is a test: crashes, desyncs (players seeing different things) and
  odd behaviour are possible. See TROUBLESHOOTING.

NETWORK (host only; guests need nothing special)
The host's PC must be reachable on three TCP ports: 27015, 27016 and 27017.
(A port is like a numbered door on your PC. 27015 is the game's own, 27016
carries guests 2 to 7, 27017 is the mod's control channel.)
- Same home network: nothing to do except the firewall question below.
- Over the internet, choose ONE:
  a) Virtual-LAN tool: you and your friends all join a free "virtual
     network" program that makes the PCs act as if they were on the same
     home network. Use the address it shows. No router change needed. This
     is usually easiest.
  b) Router port forwarding: in your router's settings, forward TCP ports
     27015, 27016 and 27017 to your PC's local address. Then friends use
     your public IP. This is a change on your router that YOU make and that
     exposes those ports to the internet; set a key, and remove the rules
     when you are done.
- Windows Firewall may ask whether the game may talk on the network when the
  host starts it. That decision is yours: choose what you are comfortable
  with. The mod and its scripts never change firewall, router or Windows
  settings.
- The key is not encryption. Do not reuse a real password as the key.

SECURITY AND TRUST
- dbghelp.dll is a small program that the game loads. It is NOT digitally
  signed, and it was given to you by a friend, so antivirus software may
  warn about it. That is your own decision: this package never asks you to
  turn off protection and you should not. Only run it if you trust the person
  who gave it to you. If in doubt, do not install it.
- The package contains no game files and nothing that identifies a person
  or PC. The mod writes log files only into your game copy (zar-logs).
- The mod only talks to the host you configure, over the ports above.

TROUBLESHOOTING
Where are the logs? In your game copy folder, in "zar-logs" (next to
dbghelp.dll), one file per run. The game also keeps its own "logs" folder.
Lines worth knowing:
- "POOL3 disabled ..." : the "own ability pool per player" feature is off on
  this PC (for example, game version differs or the settings differ). The
  game falls back to a shared guest pool. Check that everyone has the same
  game update and the same zar.ini settings.
- "PLAN3 disabled ..." : guests beyond the second cannot take part in
  planning/battle. Usually one PC has different settings (pool3/plan3) than
  the rest. Re-run Install.cmd so all PCs have the same settings.
- "HASHCHECK ... MISMATCH" (or POOLCHECK): the PCs' game states have drifted
  apart (a desync): players no longer see the same game. Note the time and
  restart the match; send the logs.
- "STALL" (in the host's log): the host's game has not moved on for a couple of
  seconds because it waits for a guest's PC (slow, frozen, or a menu is open
  there). Everybody waits meanwhile; the line names who is holding things up.
- Game opens in the real Steam version, not the copy: steam_appid.txt is
  missing in the copy. Play.cmd tells you when it detects this; run
  Install.cmd again.
- "Cannot connect": check the address and key, that the host has started
  first, that the ports are open (NETWORK), and that you used the right
  join order (first guest = game port; others = data port).
- Installer says "your game version differs": let Steam finish updating, and
  ask the host for a package built for that version.
What to send the host if something breaks: the whole zar-logs folder (zip it)
from your game copy folder, what you did, and the time. The logs contain the
addresses you connected to; check them before sharing if that matters to you.

HOW TO REMOVE IT
Double-click Uninstall.cmd (it deletes only the separate copy it made), or
simply delete the game copy folder yourself, then delete this package folder.
That removes everything. Your real Steam game is never modified; keep
launching it from Steam as usual. If you set up router port forwarding or a
firewall rule, remove those yourself too.

FILES IN THIS PACKAGE
Install.cmd / Install.ps1     make your separate game copy and settings
Play.cmd / Play.ps1           start the game copy (host or guest)
Uninstall.cmd / Uninstall.ps1 delete the copy
dbghelp.dll                   the mod (loaded by the game)
steam_appid.txt               tells the copy it is the Steam game (do not edit)
zar.ini.example               all settings explained (Install writes zar.ini)
HOST-CHECKLIST.txt            one page for the host
