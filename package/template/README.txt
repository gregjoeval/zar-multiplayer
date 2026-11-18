ZOMBIES AREN'T REAL - CO-OP MOD  (version @@MODVER@@)
=====================================================

WHAT THIS IS
The game has 2-player co-op. This mod lets up to 7 more players join: one host
and up to 7 guests (8 players), each on their own PC, each with their own
loadout and their own battle-ability pool.

Since version 17 (simplified in 18: the host only controls the password) you do everything INSIDE the game, in a small panel: choose
HOST or JOIN, type or paste the host's address and password, and see who is in.
You do not edit any file and you do not need a command window.

It is an UNOFFICIAL fan project made by a player for friends. It is not made,
approved or supported by the game's developers. The game's license (EULA)
only allows configuration mods; whether this counts is not for us to decide.
Use it at your OWN RISK and only with friends who each own the game. It is a
test version: expect bugs.

It works in your REAL game folder, so it uses your REAL saves and Steam Cloud,
like normal play. Copy your save folder (steam_cloud inside the game folder)
somewhere safe before you try it.


=====================================================================
QUICK START  (the in-game panel)
=====================================================================
INSTALL (once, everybody)
1. In Steam: right-click the game > Manage > Browse local files. That opens the
   game folder (the one with zombies-arent-real.exe). Keep it open.
2. Open zar-coop-base.zip and drag EVERYTHING inside it (the file dbghelp.dll,
   the folder "mods" and the text file) into that game folder.
   If Windows asks whether to REPLACE a file named dbghelp.dll, choose Cancel /
   "Don't replace": it means another mod or tool is already installed there.
   (If you have an older version of THIS mod there, replacing is the update.)
3. Start the game from Steam. On the start menu / globe screen you will see a
   small button in the top-left corner of the window:  CO-OP MOD.
   Click it, or press the hotkey  Ctrl+Shift+O  (change it with menu_key in
   mods\zar-coop\zar.ini; "menu_key = off" removes the hotkey).

HOST A GAME  (the person who starts the session)
1. Open CO-OP MOD > HOST A GAME.
2. A password is already filled in (press NEW for another one, SHOW to read it in
   plain letters; an empty or unusable one is replaced by a made-up one). Press
   START HOSTING. Hosting always accepts other PCs: Windows may show its firewall
   prompt the first time; allowing or refusing it is YOUR decision as the host.
3. Tell your friends YOUR ADDRESS (the panel does not look it up or show it:
   see NETWORK below for which one) and the password. COPY next to the password
   puts it on the clipboard.
4. The panel shows your password (hidden until you press SHOW, with a COPY
   button), one line saying which TCP ports must be forwarded for friends over
   the internet (the real ports of this session, normally 27015-27017), and the
   list of players: number, colour, name and ping. To test alone, start a second
   game window and join 127.0.0.1 with the password.
5. Wait until your friends are in, then play as usual (loadout, READY, start).
   Close the panel with Esc, the X, or the hotkey; reopen it any time.
6. STOP HOSTING ends the session for everybody.

JOIN A GAME  (your friends)
1. Open CO-OP MOD > JOIN A GAME.
2. Type or paste the host's address and password into their boxes (PASTE button
   or Ctrl+V pastes plain text into the box you are in). The password is hidden;
   SHOW reveals it.
3. Press JOIN. The panel says "Connecting..." (CANCEL stops it). When you are
   in, it shows the player list. LEAVE gets you out again.
4. If it fails, the panel says why in plain words (wrong password, host not
   reachable, host is full, different game version) and keeps what you typed so
   you can correct it and press JOIN again.
Start order: the host starts hosting FIRST, then the guests join. You can do it
all from the start menu: nobody has to restart the game.

WHAT THE PANEL SHOWS
- Start menu / globe: the CO-OP MOD button (top-left). It shows the state: grey =
  nothing running, green = hosting / joined (with the number of players), amber =
  connecting, red "!" = the last attempt failed.
- Host and Join work only on the start menu / globe screens. During planning or a
  battle the panel can still be opened with the hotkey to see the players or to
  LEAVE / STOP HOSTING; the HOST and JOIN buttons are greyed out with the reason.
- The panel never opens by itself and nothing in it is sent anywhere except what
  you press JOIN / HOST for.
- A note appears when scores are blocked (see LEADERBOARDS).
Keys inside the panel: Tab / Shift+Tab move between fields and buttons, Enter =
the main button (JOIN / START HOSTING), Esc closes, Ctrl+V pastes, Ctrl+C copies
the box text (a password only while it is shown), Home / End / arrows / Backspace /
Delete edit, Ctrl+A selects all. While the panel is open the game does not see
your clicks and keys.

THE PASSWORD
It is a basic door lock for your session, not encryption (see SECURITY AND TRUST).
It is shown only when you press SHOW, it is never written to the mod's log, and
it goes to the clipboard only when YOU press the COPY button next to it (the
mod never clears or restores the clipboard by itself: paste, then copy something
else if you want it gone). The mod remembers the last address and password you
used in mods\zar-coop\zar.ini (last_host, key) to prefill the panel next time.

IF THE PANEL DOES NOT SHOW
The mod checks the game's picture and input code before it draws anything. If
that check fails, or anything goes wrong while drawing, the panel switches itself
OFF for that run of the game (the game keeps running normally), the window title
says "co-op panel: overlay off" and the hotkey shows a message box explaining the
old way (below). Settings in mods\zar-coop\zar.ini: overlay = 0 turns the panel off
on purpose (no hook, nothing drawn); role = off switches the whole mod off.
The Steam overlay or another program that draws over the game may influence the
panel; if the button is missing, tell the person who gave you this mod.


=====================================================================
THE OLD WAY  (settings file and guest zip; still works)
=====================================================================
If you prefer it, or the panel is not available, hosting and joining can still
be set up with the zar.ini file (role = host / guest) and the helper scripts. The
steps below are the unchanged version-15 instructions. Note: with the base
package's default (role = menu) the old way means "Host a session.cmd" (it
switches your zar.ini to role = host) and, to get the panel back afterwards,
setting role = menu in mods\zar-coop\zar.ini.

=====================================================================
FOR FRIENDS (GUESTS)  -  three steps
=====================================================================
Your host gives you a file called  zar-coop-guest.zip  (it already contains the
host's address and the session key: you type nothing).
1. In Steam: right-click the game > Manage > Browse local files.
   That opens the game folder (the one with zombies-arent-real.exe). Keep it open.
2. Open zar-coop-guest.zip and drag EVERYTHING inside it (the file dbghelp.dll,
   the folder "mods" and the text file) into that game folder.
   If Windows asks whether to REPLACE a file named dbghelp.dll, choose Cancel /
   "Don't replace" and tell your host: it means another mod or tool is already
   installed there. (Exception: if your host told you that you have an older
   version of THIS mod installed, replacing is the update.)
3. Start the game from Steam as usual. Your host must already be hosting
   (the host starts first).
What you will see: the game window's title bar gets a short tag:
   [GUEST] looking for host...             the mod is asking the host
   [GUEST] joined as Guest 2 - host Alice  you are in; Alice is the host
   [GUEST] host refused: wrong key         the key in zar.ini is not the host's
   [GUEST] host is full                    all slots are taken (it tries again)
   [GUEST] host not reachable - playing solo
        the host did not answer when the game started, so the game started as a
        normal SOLO game and tried nothing. Ask the host to start first, then
        quit and start the game again.
   [GUEST] left / host gone                the connection to the host was lost
   [GUEST] mod inactive: game version differs   (see GAME UPDATES below)
Since version 14 the mod also says the important things INSIDE the game, with the
game's own blue message text (see IN-GAME MESSAGES below): who joined or left, who
is in the session, why a guest could not join and, in a battle, every player's ping.
To turn the mod off for a while (the game then runs exactly as without it):
   open the folder mods\zar-coop in the game folder and double-click
   "Turn mod OFF.cmd". "Turn mod ON.cmd" switches it on again. This takes effect
   the next time the game starts.
To remove it for good: see HOW TO REMOVE IT.


=====================================================================
FOR THE HOST
=====================================================================
1. Install the BASE package (zar-coop-base.zip) exactly like a friend does
   (steps 1 and 2 of QUICK START, with that zip). It starts with the panel (role = menu).
2. Open the folder  mods\zar-coop  in the game folder and double-click
   "Host a session.cmd". It shows your PC's network addresses; you pick the one
   your friends will use (or type another: for example your public address) and
   confirm. It then
   - saves your current zar.ini as zar.ini.backup-1 (-2, ...) and writes a new
     one: role = host, bind = 0.0.0.0 (other PCs may connect) and a KEY (a
     shared password; your earlier key is reused if there is one),
   - makes the folder  mods\zar-coop\send-to-friends  with  zar-coop-guest.zip
     (the same files plus a ready-made zar.ini: role guest, your address, the
     key; never your logs or your own settings) and a short message to paste.
   It needs no administrator rights, changes nothing outside the game folder
   and uses only programs that are part of Windows (tar.exe, certutil, ipconfig).
   If it says the folder is not writable (some "Program Files" setups), either
   run it as administrator yourself (right-click) or copy the game folder to a
   place you own.
3. Send  zar-coop-guest.zip  and the three-line message to each friend. The zip
   contains the session KEY, so send it privately to people you trust. (The key
   is only a basic door lock, NOT encryption: anyone watching the network could
   read it.)
4. Make sure friends can reach you (NETWORK below).
5. START ORDER: you start the game from Steam FIRST and wait in the co-op menu
   (your title bar says "[HOST] hosting, waiting for players"). Then the guests
   start their game from Steam (one after another is best; several at the same
   moment also works). The title bar follows who is in:
   "[HOST] hosting: 3 players (Alice, Bob, Carol)".
6. Everyone picks a loadout and presses READY. You start the battle.
   More in HOST-CHECKLIST.txt.
When you are done: double-click "Stop hosting.cmd" (sets role = off again, keeps
your key and a backup of zar.ini) and remove any router port forwarding you made.
New friends later: just run "Host a session.cmd" again: the key stays the same,
so the old guest zip keeps working if the address is unchanged.


=====================================================================
NETWORK (host only; guests need nothing special)
=====================================================================
The host's PC must be reachable on three TCP ports: 27015 (the game's own),
27016 (extra guests 2 to 7) and 27017 (the mod's handshake).
- Same home network: nothing to do except the firewall question below.
- Over the internet choose ONE:
  a) a virtual-LAN tool: you and your friends all join a "virtual network"
     program that makes the PCs act as if on one home network. Use the address
     it shows. No router change needed. Usually easiest.
  b) router port forwarding: forward TCP 27015, 27016 and 27017 to your PC.
     That is a change YOU make on YOUR router and it exposes those ports to the
     internet: the key matters then, and remove the rules afterwards.
- Windows Firewall may ask whether the game may talk on the network when the
  host starts. That decision is yours. The mod and its scripts never change
  firewall, router or Windows settings.
- A host who hosts from the panel (or whose zar.ini says bind = 0.0.0.0, what "Host a session.cmd" writes) accepts other PCs (the panel has no "this PC only" choice any more; a role = host zar.ini with bind = 127.0.0.1 still means this PC only, and nobody on
  the network can reach the mod's ports. The game's own port 27015 is always opened by the game itself for the first guest.)


=====================================================================
WHAT YOU NEED
=====================================================================
- Windows 10 or 11 (nothing else to install; the .cmd helpers only use programs
  that are part of Windows).
- Your own copy of the game on Steam. EVERYONE must have the SAME game version
  as the host. This mod was built for the game whose zombies-arent-real.exe has
  the SHA-256 fingerprint
     @@EXE_SHA256@@


GAME UPDATES (what happens on a different game version)
The mod checks the game's code before it touches anything. On a game update it
does not know it switches ITSELF OFF COMPLETELY for host and guest: the game starts as
a normal solo game (no co-op argument is supplied, no hook is installed, no
network port is opened). The title bar says "mod inactive: game version differs"
and a single message box says the same, once per game version, a moment after the
game window appears (it never blocks the game). Co-op through the mod works again
when an updated mod is installed: ask whoever gave it to you.
(Why not keep going? A half-working relay on code it could not verify could
desync a session or corrupt a match; starting solo is safe and obvious.)


=====================================================================
OPTIONAL TOOLS (all in mods\zar-coop, plain .cmd files, no administrator rights)
=====================================================================
Host a session.cmd / Stop hosting.cmd   see FOR THE HOST
Turn mod OFF.cmd / Turn mod ON.cmd      create / delete the file DISABLED (the
                                        loader then skips the mod at the next start)
Setup.cmd                               the old console setup (asks questions,
                                        writes zar.ini). Not needed any more; it
                                        also accepts a loader that is already in place
Remove.cmd                              HOW TO REMOVE IT
You can also edit mods\zar-coop\zar.ini with Notepad (role = off / host / guest /
steam-observe; zar.ini.example lists every option) and start the game again.
Without the helper files: Steam > game > Properties > Launch options accepts
--coop-host 27015  or  --coop-join <host address>:27015 ; then the mod
leaves the command line as it is.


=====================================================================
HELPING TEST: STEAM OBSERVE MODE  (for two players: the tester and one friend)
=====================================================================
Purpose: we want to find out whether this mod could one day work through Steam
itself (the game's own INVITE FRIEND) so that nobody has to forward ports. That
cannot be tried on one PC, so this test only WATCHES what the game and Steam do
during a completely normal 2-player Steam co-op game and writes it into a log.
Observe mode changes NOTHING in the game: the mod does not touch the game's
messages, does not open any port, supplies no start-up arguments, does not
guard or block anything and needs no key or firewall change. (Its only visible
effect: the window title gets the tag " [OBSERVE]".) For each Steam call
the game makes, the mod calls the real Steam function with the same arguments,
hands back the same answer, and writes one log line. You play exactly as without
the mod (if the game behaves differently, please tell us: that would be a bug).
Both of you need this version and the same game version (the game itself needs
that for co-op anyway).
1. Both: install  zar-coop-observe.zip  like any other zip (FOR FRIENDS steps 1
   and 2, with that zip). It is already set to role = steam-observe: no Setup,
   no questions. (If you already have a zar.ini, the drag-in asks whether to
   replace it: say yes for this test, or edit the line  role = ...  to
   role = steam-observe  yourself.)
2. Both: start the game from Steam as usual (no arguments). The title bar says
   "[OBSERVE]".
3. Host: open the co-op menu and press INVITE FRIEND, pick the friend. Friend:
   accept the invitation in Steam; the game joins by itself.
4. Play a normal match: planning (place things, loadouts, READY) and then at
   least two minutes of battle.
5. One of you leaves the co-op session from the game's menu; the other stays for
   about ten seconds. Then both quit the game normally (the game's Quit, not the
   Task Manager: the summary at the end of the log is written when the game
   closes).
6. Each of you: zip the folder mods\zar-coop\logs and send it (the files are
   named zar-steam-observe-<number>.log).
To go back to normal: double-click "Turn mod OFF.cmd", or set  role = off  in
zar.ini, or remove it (HOW TO REMOVE IT).
Which log lines answer which question (for the developer who reads the two logs):
  1 Is the first message delivered after the host accepted the session?  Host log:
    "CB id=1251 NetMessagesSessionRequest", "NET AcceptSessionWithUser ... ms after its
    session request", "TIMING first message from user#N: kind=... message_number=...",
    "TIMING that is ... ms after AcceptSessionWithUser". Guest log: "SEND ... kind=Hello(1)
    ... result=". Delivered = the host's first message from the guest is that Hello with
    message_number=1; anything else (or no such line) = the first message was lost.
  2 How large are the real frames?  Every message of 64 KiB or more is its own line
    ("BIG size=<exact>"); "STATS tx|rx ... largest ... B (kind)", "STATS ... per kind"
    (max per kind), "STATS ... sizes: >=64KiB ... >=256KiB ... >=512KiB ...".
  3 Order and content of lobby / session callbacks: the "CB id=504 / 506 / 333 / 1251 /
    1252 ..." lines (result codes, user changed, state flags, failure reasons) together with
    the "LOBBY ..." and "NET Accept / Close ..." lines, in time order, in both logs.
  4 Send result codes: "STATS send results: code=count", every "SEND ... NON-SUCCESS" line,
    and "send results other than success" in the once-per-second "SUM tx" lines.
  5 Latency: "STATS ping->pong round trip ... min/avg/max/p50/p95", and "STATS Seal tx ...
    sealed-ahead ... ticks" (the game's input delay in ticks) with "ticks/s".
  6 What the config calls set: the "CFG SetGlobalConfigValueInt32 value=... int_value=..." lines.
What the log CONTAINS: when the game creates / joins / leaves a Steam lobby, asks
Steam who is in it, opens the invite dialog; every Steam notification the game
picks up (numbers and short decoded fields such as result codes and "member
joined / left"); when a session with the other player is accepted; for every
message the game sends or receives: time, size, the result code, the message
kind (Hello, Seal, Start, Plan ...) and at most the first 24 bytes in hex.
Frequent messages (Seal, Hash, Ping, Pong, Cursor, Cmd ...) appear as one
summary line per second. Counts, largest message sizes, round-trip times and
a summary are written every minute and when the game closes.
What the log does NOT contain: no Steam IDs (every ID is replaced by a number
that is only valid inside that one file: user#1, user#2, lobby#1, and "self" /
"lobby-owner" marks), no player names (only the length of the name in the
Hello message), no IP addresses, no folder names, no user name, no chat or
other text (every run of 5 or more readable characters in a hex dump is replaced
by <text:N>), nothing from your PC but timings and sizes (plus the game exe's file name, the process number and the UTC start time on the first line). Look at the file
before you send it if you want to be sure; it is a plain text file. The same
rules apply to the log file of your friend; the two logs can be put side by
side by their times (each file starts at 0).


==================================================================================================================================
IN-GAME MESSAGES  (version 14, changed in version 15)
=====================================================================
Until version 13 the status was only in the window's title bar. Now, when the
session has MORE THAN ONE guest (3 or more players), the game itself shows it,
in the game's own blue message text:
- When somebody joins or leaves, every player gets one short message:
     CO-OP: Dan joined - 3 players
     CO-OP: Guest 3 left - 2 players
  and a guest who joins gets one about himself:
     CO-OP: joined as Guest 2 - host Carol, 3 players
  Several joins or leaves in a row are merged ("CO-OP: 3 players joined - 7
  players"). Only one message is shown at a time; the next one waits at
  least 4 seconds. A message waits until a message of the game itself (for example
  its own "CO-OP: Dan joined") has finished and never cuts it off.
- On the globe / menu screen the message is the game's usual status line at the
  bottom left. NEW in version 15: a few seconds after the last notice that line
  settles on a roster summary, so it does not keep saying "X joined" for ever:
     CO-OP: 5 players - Carol (host), Guest 1, Guest 2 +2
  (everybody in the session, host first; the line is at most 56 characters so that it stays clear of the DAILY CHALLENGE button, a longer list is cut with "+K"). It is
  refreshed when the roster changes (the notice first, the summary after it), it
  is never written over a message the game put there itself, and it is not touched
  any more once the session has ended. In a battle or in planning a notice is the
  game's usual message flash on the map, which fades after a few seconds.
- A guest who cannot join is told the same way: "CO-OP: host not reachable -
  playing solo", "CO-OP: host refused - wrong password", "CO-OP: host is full -
  will keep trying", and after a session of 3 or more players "CO-OP: lost the
  host - the session has ended".
- THE GREEN BOX is the game's own again. Version 14 also changed the green
  "... CONNECTED" box at the bottom right of the globe screen; version 15 does
  not touch it at all: it shows exactly what the unmodified game shows.
- THE PING OF EVERY PLAYER (new in version 15). In planning and in battles the game
  has a blue status line "CO-OP  with <name>  <ms> ms" (its ping to its one
  partner). With 3 or more players the mod puts every player's ping into that
  same line, using the game's own wording around it. The line ends with the
  game's own partner and the game's own number, the other players come first:
     on the host (Guest 1 is the game's partner):
        CO-OP  with Guest 2 38 ms, Guest 3 45 ms, Guest 1  12 ms
     on Guest 2 (the host is the game's partner):
        CO-OP  with Guest 1 32 ms, Guest 3 65 ms, Carol  20 ms
  What the numbers are (ping = round trip in milliseconds, smoothed a little):
     - on the HOST: each guest's round trip between the host and that guest;
     - on a GUEST: the last entry (the host) is that guest's own round trip to the
       host - the game's own number; another guest's number is YOUR round trip to
       the host PLUS THAT GUEST's round trip to the host, because everything between
       two guests travels through the host (it is what a message from you to that
       player really takes).
  Numbers of 999 or more show as "999+". A player without a measurement yet is
  shown by name only. With many players the names are shortened in a fixed
  way ("Guest 2" becomes "G2", other names are cut to 4 letters) and the last
  players are replaced by "+K"; the whole text never exceeds 56 characters
  between the game's words. The host measures its guests and sends the table to
  the guests about once a second (a small private message; a guest with an older
  version simply ignores it and sees the line as before). The line only appears with a
  session of 3 or more players. The other co-op status lines (waiting, the other
  player in a menu, "waiting for ...") are the game's own.
With just a host and ONE guest NOTHING changes: no message, no changed line (the
game announces its one partner by itself). The title-bar tags stay as before.
Names are shown as plain letters (anything else becomes "?"), and a name that is
the session key is replaced by "Guest n": the key is never shown or logged.
The game writes every message it shows into its own log (game folder, logs\) as
"told the player: ..."; that is how it was tested without anybody looking.
The switch: in zar.ini  messages = 0  turns all of this off (messages = 1, the
default, turns it on); ZAR_MESSAGES does the same for one start. With
role = off nothing is hooked at all, as before.
How it works, in short (details: WHAT-IT-DOES.txt): two checked hooks. One
runs once per frame on the game's main thread, right before the screen is drawn,
and is the only place where the game's message routine is called; the mod's
other threads only put messages into a queue. The other changes only the {name}
word of the two status lines. Nothing the game simulates, saves or sends is
touched. If the game's code is not what the mod was written for (a game update)
the messages are not installed and the rest of the mod behaves as before.

=====================================================================
WHAT WORKS, WHAT DOES NOT YET
=====================================================================
- Each player has their own loadout and their own ability pool.
- Everybody sees everybody's mouse cursor and name plate on the map, and every
  "ping" (a ring that grows and fades where a player held Left Alt and
  left-clicked the map). The game itself only shows ONE partner cursor; with more players
  the mod draws the others with the game's own drawing code, one more time per
  player: the host is blue and guest 1 orange (the colours in the game's
  config.ini [coop]), the others get fixed colours (green, purple, yellow,
  white, red, grey) chosen to stay apart for colour-blind players, and every
  cursor carries its player's name ("Guest 3" if the game has no name for it).
  Every ping ring is drawn in the colour of the player who made it, the same
  colour as that player's cursor, on every PC (your own pings too). It is drawing
  only: nothing in the battle, the planning or the saves depends on it. With just
  a host and ONE guest nothing changes at all. Set  cursors = 0  in zar.ini to
  switch it off (then you see only the partner the game itself shows). Everybody
  sees these extra cursors only if they run this version; a player who has it off
  simply does not see them.
- In-game messages, the roster summary and every player's ping in the in-game co-op
  line (versions 14 and 15, see IN-GAME MESSAGES). Set  messages = 0  in zar.ini to
  switch them off.
- Things guests place during planning belong to one shared "guest" seat (the
  game has only one guest seat). Guests can edit each other's placements.
- Whenever one player opens their menu or pause screen it shows for everybody.
- Lockstep: a slow or frozen PC slows down or stalls EVERYONE. Close heavy
  programs.
- Joining in the middle of a battle: you are a spectator until the next
  planning phase.
- Names: players the game has no name for show as "Guest 2", "Guest 3" ...
- A guest who never presses READY blocks the start (by design).
- A guest whose host does not answer when the game starts plays a normal solo
  game (see FOR FRIENDS). It does not retry later: restart the game.
- How far this has been tested: everything so far ran on ONE PC with several
  game windows. The in-game messages (versions 14 / 15) were tested with a host and
  up to 4 guests: the notices, the blue roster summary and the unchanged green box
  were checked on screen and in the game's own log; the ping line of version 15
  was run through the game's own text routine (with artificial delays to give the
  numbers different values) but NOT looked at in a real battle or in planning yet:
  there it is not known whether a long line is clipped at the edge of the screen. A host with 2 guests has been played through planning and
  battles, with cursors, name plates and ping colours checked on screen. NOT
  tested yet: battles with 3 or more guests (only their start-up and handshake
  were tested, up to 4 guests), separate PCs and real networks, a game started
  from Steam in the real game folder, and the leaderboard block during a real
  upload. Crashes and desyncs are possible; please report what you see.


=====================================================================
LEADERBOARDS
=====================================================================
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


=====================================================================
SECURITY AND TRUST
=====================================================================
- dbghelp.dll (the loader) and zar-coop.dll are NOT digitally signed and came
  from a friend, so Windows or antivirus software may warn. That is your own
  decision; this package never asks you to turn off protection and you should
  not. Only use it if you trust the person who gave it to you. The complete source
  is in the src folder and WHAT-IT-DOES.txt explains the files; you can check the
  SHA-256 hashes in version.txt and rebuild the DLLs yourself (instructions in
  WHAT-IT-DOES.txt).
- A guest zip made by a host contains the host's address and the session key,
  and nothing else about the host (no logs, no settings, no names).
- The package contains no game files and nothing that identifies a person or PC.
  The mod writes only inside mods\zar-coop (logs\, zar.ini backups, a small marker
  file for the game-version notice, and the send-to-friends folder of a host).
- The key is not encryption. Do not reuse a real password as the key.


=====================================================================
SAVES
=====================================================================
The mod never reads or writes your saves. Co-op sessions use your real saves
like normal play (Steam Cloud included), so back them up first (see top).


=====================================================================
TROUBLESHOOTING
=====================================================================
Logs: mods\zar-coop\logs (one file per run; at most 12 files / 40 MB are kept).
By default only short one-line events are logged. Set  debug = 1  in zar.ini
only when hunting a bug (very large logs). The game keeps its own "logs" folder.
Lines worth knowing:
- "role = off" (logs\zar-coop-off.txt): the mod is switched off (default).
- role = steam-observe writes logs\zar-steam-observe-<number>.log instead of the
  usual log. Its first lines say "INSTALL OK: all 19 slots verified" when the
  observer is active; "INSTALL REFUSED (...)" means the game or Steam files were
  not what the mod expected: then NOTHING was changed and the log has no Steam
  events (please send it anyway).
- "VERSION: ..." : the game's code differs; the mod is inactive (GAME UPDATES).
- "REACH: ..." / "SOLO: ..." (guest): the start-up check of the host's control port
  and its result. solo_fallback = 0 in zar.ini turns the check off.
- "POOL3 disabled ..." : the "own ability pool per player" feature is off on
  this PC (game version differs / settings differ). Everybody needs the same game
  update and the same pool3 / plan3 settings (the defaults are fine).
- "PLAN3 disabled ..." : guests beyond the second cannot take part in battles.
- "MSG enabled ..." : the in-game messages are on. "MSG disabled (...)" : off on
  this PC (messages = 0, or the game version differs). "MSG DISABLED at run time" :
  something unexpected happened; only this feature was switched off. "MSG shown
  (...)" : a message was handed to the game (the game logs it too).
- "CURSORS enabled ..." : the cursor / name plate / ping drawing for more than two
  players is on. "CURSORS disabled (...)" : it is off on this PC (cursors = 0, or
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
Typical problems:
- "host not reachable - playing solo": host not started yet / wrong address /
  ports 27015-27017 not open (NETWORK). Fix it, then restart the game.
- "wrong key": the host changed the key (a new zip was made with a new key); ask
  for the current zip.
- Windows asked to replace dbghelp.dll: do not replace it (see FOR FRIENDS).
What to send the host if something breaks: the mods\zar-coop\logs folder (zip
it), what you did and the time. Logs contain the addresses you connected to and
player names; look before sharing if that matters to you.


=====================================================================
HOW TO REMOVE IT
=====================================================================
Double-click  mods\zar-coop\Remove.cmd . It deletes the loader file next to the
game's exe (only if it is this mod's loader) and the text file
zar-coop-READ-ME-FIRST.txt. Then delete the folder mods\zar-coop yourself. That
removes everything; no game file was ever changed. If you set up router port
forwarding or a firewall rule, remove those yourself too.
(By hand: delete dbghelp.dll and zar-coop-READ-ME-FIRST.txt from the game folder
and delete the folder mods\zar-coop.)


=====================================================================
FILES
=====================================================================
In the game folder (the zip puts them there):
  dbghelp.dll                       the loader (the game loads a file with this name at start-up)
  zar-coop-READ-ME-FIRST.txt        a short note
  mods\zar-coop\zar-coop.dll        the mod
  mods\zar-coop\zar.ini             your settings; zar.ini.example lists every option
  mods\zar-coop\*.cmd               the optional tools above
  mods\zar-coop\README.txt, WHAT-IT-DOES.txt, HOST-CHECKLIST.txt, version.txt
  mods\zar-coop\loader\dbghelp.dll  a spare copy of the loader (Setup.cmd and the host tool use it)
  mods\zar-coop\src\                full source, build script, expected hashes
  mods\zar-coop\logs\               created by the mod while it runs
  mods\zar-coop\DISABLED            exists only while the mod is turned off
