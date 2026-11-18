ZOMBIES AREN'T REAL - CO-OP MOD  (version @@MODVER@@)
=====================================================

WHAT THIS IS
The game has 2-player co-op. This mod lets up to 7 more players join: one host
and up to 7 guests (8 players), each on their own PC, each with their own
loadout and their own battle-ability pool.

It is an UNOFFICIAL fan project made by a player for friends. It is not made,
approved or supported by the game's developers. The game's license (EULA)
only allows configuration mods; whether this counts is not for us to decide.
Use it at your OWN RISK and only with friends who each own the game. It is a
test version: expect bugs.

IMPORTANT: unlike earlier versions this one works in your REAL game folder,
so it uses your REAL saves and Steam Cloud, like normal play. Copy your save
folder (steam_cloud inside the game folder) somewhere safe before you try it.
With role = off (the default) the mod does nothing and the game runs exactly as
without it, so normal solo play is not affected.

WHAT YOU NEED
- Windows 10 or 11 (nothing else to install; Setup.cmd only uses programs that
  are part of Windows).
- Your own copy of the game on Steam. EVERYONE must have the SAME game version
  as the host. This mod was built for the game whose zombies-arent-real.exe has
  the SHA-256 fingerprint
     @@EXE_SHA256@@
  Setup.cmd checks it for you. On a different version the mod stays dormant
  (the game keeps working; the extra-player features stay off) until it is rebuilt for it.
- The host needs a way for friends to reach their PC (see NETWORK).

INSTALL (once per PC)
1. In Steam: right-click the game > Manage > Browse local files. That opens the
   game folder (the one with zombies-arent-real.exe).
2. Unzip the package INTO that folder. You get a new folder "mods\zar-coop"
   inside the game folder. (If the zip is unpacked with an extra folder level,
   move so that the file zombies-arent-real.exe is exactly two folders above
   Setup.cmd.)
3. Open mods\zar-coop and double-click Setup.cmd. It
   - checks the location and the game version (warns if different),
   - copies ONE small file, loader\dbghelp.dll, next to the game's exe (the
     game loads a file with that name at start-up; the name must stay),
   - makes zar.ini (the settings) and asks 2-3 questions: host / guest / leave
     it off; for a host whether friends join from other PCs (then it makes a
     KEY); for a guest the host's address and the key.
   It stops (and changes nothing) if a different dbghelp.dll is already there.
   It needs no administrator rights. If Windows refuses to write into the game
   folder (some "Program Files" setups), the message tells you what to do; it
   never elevates by itself.
4. Start the game from Steam as usual. There is nothing else to launch and no
   command-line arguments to type: the mod supplies the co-op start-up
   arguments (--coop-host / --coop-join) from zar.ini. (If you ever need to
   start it by hand: Steam > game > Properties > Launch options accepts
   --coop-host 27015  or  --coop-join <host address>:27015 ; then the mod
   leaves the command line as it is.)
If Windows shows "Windows protected your PC" or your antivirus complains,
read SECURITY first.

HOW TO HOST
1. Run Setup.cmd, answer 1 (host). Say "y" if friends join from OTHER computers:
   Setup makes a random KEY (a shared password) and shows it. (The key is only
   a basic door lock, NOT encryption: anyone watching the network could read it.
   Share it privately and with people you trust.)
   Later you can edit mods\zar-coop\zar.ini with Notepad (role, bind, key).
2. Tell each friend: YOUR ADDRESS (the IP address they connect to; on the same
   home network the "IPv4 Address" shown by typing ipconfig in a Command
   Prompt; over the internet your public IP or the address your virtual-LAN
   tool gives you) and THE KEY. Nothing else: they do NOT need to know whether
   they are the first guest; the mod works that out.
3. Start the game from Steam. It starts hosting by itself (the game's own
   log, in the game's "logs" folder, says "hosting a direct link on port ...").
   Wait in the co-op menu for your friends. More in HOST-CHECKLIST.txt.
4. Everyone picks a loadout and presses READY. You start the battle.

HOW TO JOIN
1. Run Setup.cmd, answer 2 (guest). Enter the host's address (without a port)
   and the key. (Or edit zar.ini: role = guest, host = ..., key = ...)
2. When the host says the game is waiting, start the game from Steam. It joins
   by itself. The first guest connects through the game's own port, the others
   through the mod's; the host decides, you do nothing.
3. Wrong address or key: the mod's log (mods\zar-coop\logs) says why
   ("SLOT: the host REFUSED this guest: wrong or missing key" / "cannot reach the host").

SWITCH IT OFF WITHOUT REMOVING IT
Edit mods\zar-coop\zar.ini and set   role = off   (the default). The mod then
does nothing at all: no hooks, no network, the game is unmodified. To stop the
loader from even loading the mod, create an empty file named DISABLED in
mods\zar-coop. Delete it to enable again.

WHAT WORKS, WHAT DOES NOT YET
- Each player has their own loadout and their own ability pool.
- Everybody sees everybody's mouse cursor and name plate on the map, and every
  "ping" (a ring that grows and fades where a player held Left Alt and
  left-clicked the map). The game itself only shows ONE partner cursor; with more players
  the mod draws the others with the game's own drawing code, one more time per
  player: the host is blue and guest 1 orange (the colours in the game's
  config.ini [coop]), the others get fixed colours (green, purple, yellow,
  white, red, grey) chosen to stay apart for colour-blind players, and every
  cursor carries its player's name ("Guest 3" if the game has no name for it).
  Every ping ring (Alt+left-click on the map) is drawn in the colour of the player
  who made it, the same colour as that player's cursor, on every PC (your own
  pings too). It is drawing only: nothing in the
  battle, the planning or the saves depends on it. With just a host and ONE guest
  nothing changes at all. Set  cursors = 0  in zar.ini to switch it off (then
  you see only the partner the game itself shows). Everybody sees these extra
  cursors only if they run this version; a player who has it off simply does not
  see them.
- Things guests place during planning belong to one shared "guest" seat (the
  game has only one guest seat). Guests can edit each other's placements.
- Whenever one player opens their menu or pause screen it shows for everybody.
- Lockstep: a slow or frozen PC slows down or stalls EVERYONE. Close heavy
  programs.
- Joining in the middle of a battle: you are a spectator until the next
  planning phase.
- Names: players the game has no name for show as "Guest 2", "Guest 3" ...
- A guest who never presses READY blocks the start (by design).
- How far this has been tested: everything so far ran on ONE PC with several
  game windows. A host with 2 guests has been played through planning and
  battles, with cursors, name plates and ping colours checked on screen. NOT
  tested yet: battles with 3 or more guests (only their start-up and handshake
  were tested, up to 4 guests), separate PCs and real networks, a game started
  from Steam in the real game folder, and the leaderboard block during a real
  upload. Crashes and desyncs are possible; please report what you see.

LEADERBOARDS
The game can post scores to Steam leaderboards. The mod blocks score uploads
for any session it has MODIFIED: once more than one guest has connected during
that run of the game, or extra ability pools / planning are in use. The upload
then simply "fails" (the game treats it as an ordinary failed upload and moves
on) and a LEADERBOARD line says so in the mod's log. A session with the host
and exactly ONE guest, with nothing rewritten, is plain 2-player co-op: the
game behaves as it always did there and the mod does not interfere. Close and
restart the game after a modified session if you want scores to count again
(the block lasts until the game is closed). Achievements and other Steam stats
are not touched by the mod.

NETWORK (host only; guests need nothing special)
The host's PC must be reachable on three TCP ports: 27015 (the game's own),
27016 (extra guests 2 to 7) and 27017 (the mod's handshake).
- Same home network: nothing to do except the firewall question below.
- Over the internet choose ONE:
  a) a virtual-LAN tool: you and your friends all join a "virtual network"
     program that makes the PCs act as if on one home network. Use the address
     it shows. No router change needed. Usually easiest.
  b) router port forwarding: forward TCP 27015, 27016 and 27017 to your PC.
     That is a change YOU make on YOUR router and it exposes those ports to the
     internet: set a key, and remove the rules afterwards.
- Windows Firewall may ask whether the game may talk on the network when the
  host starts. That decision is yours. The mod and its scripts never change
  firewall, router or Windows settings.
- The key is not encryption. Do not reuse a real password as the key.
- Only a host who set  bind = 0.0.0.0  accepts other PCs on the mod's two ports.
  With the default (bind = 127.0.0.1) nobody on the network can reach them.

SECURITY AND TRUST
- dbghelp.dll (the loader) and zar-coop.dll are NOT digitally signed and came
  from a friend, so antivirus software may warn. That is your own decision; this
  package never asks you to turn off protection and you should not. Only use it
  if you trust the person who gave it to you. The complete source is in the
  src folder and WHAT-IT-DOES.txt explains the files; you can check the SHA-256
  hashes in version.txt and rebuild the DLLs yourself (instructions in
  WHAT-IT-DOES.txt).
- The package contains no game files and nothing that identifies a person or PC.
  The mod writes only inside mods\zar-coop (logs\ and, from Setup, zar.ini).
- A game update changes the game's code: the mod notices (it verifies the exact
  code it needs) and goes dormant until a new build for that version exists.
  Setup.cmd warns about this when it sees a different exe fingerprint.

TROUBLESHOOTING
Logs: mods\zar-coop\logs (one file per run; at most 12 files / 40 MB are kept).
By default only short one-line events are logged. Set  debug = 1  in zar.ini
only when hunting a bug (very large logs). The game keeps its own "logs" folder.
Lines worth knowing:
- "role = off" (logs\zar-coop-off.txt): the mod is switched off (default).
- "POOL3 disabled ..." : the "own ability pool per player" feature is off on
  this PC (game version differs / settings differ). Everybody needs the same game
  update and the same pool3 / plan3 settings (the defaults are fine).
- "PLAN3 disabled ..." : guests beyond the second cannot take part in battles.
- "CURSORS enabled ..." : the cursor / name plate / ping drawing for more than two
  players is on (a following line "CURSORS ping colours ON" means the per-player ping colours are on too). "CURSORS disabled (...)" : it is off on this PC (cursors = 0, or
  the game version differs) and everything else works as before. "CURSORS
  DISABLED at run time" : the mod saw something unexpected while drawing and
  switched only this feature off for the rest of the session.
- "HASHCHECK ... MISMATCH" / "POOLCHECK ... MISMATCH": the PCs' game states have
  drifted apart (a desync). Note the time, restart the match, keep the logs.
- "STALL" (host log): the host waits for a guest's PC; the line names who.
- "SLOT: ..." lines: which link the host gave a guest, or why it refused
  (wrong key, all 7 slots in use).
- "ARGS: ..." : whether the start-up arguments were supplied.
- "LEADERBOARD: ..." : an upload guard was installed / an upload was blocked.
- "Cannot connect": check address, key, that the host started first, and that
  ports 27015-27017 are open (NETWORK).
What to send the host if something breaks: the mods\zar-coop\logs folder (zip
it), what you did and the time. Logs contain the addresses you connected to and
player names; look before sharing if that matters to you.

HOW TO REMOVE IT
Run Remove.cmd (it deletes only the loader file next to the game's exe, and only
if it is this mod's loader), then delete the folder mods\zar-coop yourself. That
removes everything; no game file was ever changed. If you set up router port
forwarding or a firewall rule, remove those yourself too.

FILES (all in mods\zar-coop)
Setup.cmd / Remove.cmd   install / remove the loader (plain batch files)
loader\dbghelp.dll       the loader as shipped (Setup copies it next to the exe)
zar-coop.dll             the mod
zar.ini                  your settings (Setup creates it); zar.ini.example lists every option
README.txt, WHAT-IT-DOES.txt, HOST-CHECKLIST.txt, version.txt
src\                     full source, build script, expected hashes
logs\                    created by the mod while it runs