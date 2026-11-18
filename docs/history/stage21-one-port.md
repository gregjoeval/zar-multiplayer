# One public port (stage 21, mod 19.0): design notes

## Why accept substitution (option a) and not a loopback bridge (option b)
Evidence from the game (stage18 `runtime-role.md`, stage2 `protocol.md`) and from the first live run:
* The host routine binds `0.0.0.0:P` (the length passed to `bind` is **128**, not 16: the v18 rewrite compared `l == sizeof(sockaddr_in)` and therefore never matched; fixed, `l >= 16`), `listen(1)`,
  non-blocking, then polls `accept()` from its frame loop. The accept hook was already in place.
* The connected socket is made non-blocking by the game itself (`ioctlsocket`, protocol.md); the game sets no other option the mod has to reproduce. The mod hands over the socket
  non-blocking and does **not** set TCP_NODELAY on it (the game's own accepted socket had the OS default), so socket behaviour matches the old direct connection.
* The game closes its own listener once its guest is up (live: only the public listener remains in `Get-NetTCPConnection` with a guest connected) and its leave path closes the accepted socket:
  both work on any socket.
* The preamble is read with exact-length `recv` calls (7 bytes, then exactly what the type needs), so nothing of the game's stream is ever consumed by the door.
Option (a) therefore needs no copying, no extra thread and no pipe state, and the relay keeps running on the very socket the game uses (`g_s1`). Option (b) would add a second hop, a pump
thread, half-close handling and a peer-address difference, and would still leave the internal listener usable by local programs. With (a) a connection that reaches the internal listener on its own
is closed by the same hook (it can never become guest 1); live (f): closed 2 ms after being accepted by the OS.
Live: `getpeername` on the substituted socket returns the real guest address (the hook fills it), the game's log shows the normal `link Waiting -> Up (Tcp)`, Hello / Where / Rules.

## Listener layout (host, open to other PCs)
`0.0.0.0:P` mod (the only non-loopback listener) + `127.0.0.1:<ephemeral>` the game (bind rewritten to port 0; the OS picks a free port, so several hosts on one PC and a busy P+1 never matter).

## Wire
Every connection to P starts with `"ZCOP" | proto u16 (19) | type u8 | 0` (+ `nonce u64` for data = 16 bytes). Control connections are answered with an 8-byte ack (`ok` / `version differs` / `busy`),
data connections get no answer. Bad magic is decided at the first wrong byte; a different protocol number gets the `version differs` ack. Control frames after the ack are unchanged
(hello with the key, SLOT, ASSIGN, roster, latency 0x3B, cursors, pool hashes, mode). The SLOT answer still carries a port; it is always P.
A data connection is bound to the authenticated control link that sent the same nonce in its (key-checked) hello: link 1 = guest 1 (handed to the game), link 2 = extra guest (relay).

## Hardening
32 unauthenticated connections, 4 per source, 4 control connections without a valid hello (2 per source), 3 s preamble deadline (no extension by dribbling), 5 s hello deadline (session),
10 failed handshakes in 20 s pause a source for 6 s (x2 for repeat offenders within 5 min, max 48 s, paused sources are never evicted from the 48 source records); refused connections get a
best-effort `busy` ack and a graceful close (a plain close with unread input is a reset that can discard the ack: found live with a same-source flood, fixed with a short linger list).

## Known consequences / limits
* A v19 guest dialling a v18 host reaches the v18 *game* listener: the guest fails in ~150 ms ("not a compatible host"), but the v18 game saw a stranger's bytes and ended its session
  (observed: host `failed(ended-in-game)`). Nothing can be done on the v19 side.
* The key and the nonce are plain text on the wire (as before); the key is a door lock, not encryption.
* Battles were not driven (cannot be, without UI): all battle-time code paths are untouched except that guest 1's socket now comes from the mod's listener.
