// zarapi.h (stage 18; mod 19.0: one port per session) - the run-time co-op API of zar-multiplayer.dll for the in-game menu / overlay. PUBLIC: plain C types and prototypes only, no Windows or game types.
// The implementation is in zarhook.c (inside the same DLL) and runtime.h; the pure parts (state machine, address / key checks, ini merge, test-control parser) are in rtapi.h.
//
// Preconditions: the process was started with role = menu in zar.ini (otherwise every call is refused with ZAR_E_NOT_MENU) and the game build is the one the mod was written for
// (otherwise ZAR_E_VERSION and nothing is hooked). Nothing is done at start-up in role menu: no listener, no socket, no co-op argument; a session exists only after zar_host / zar_join.
//
// THREADS. zar_host / zar_join / zar_leave / zar_cancel / zar_state / zar_saved_* may be called from ANY thread of the mod (including the game's main thread, e.g. from a draw or input hook).
// They never block on the network or on the game: they validate, change the state under a short lock, queue the work for the mod's controller thread and return at once. The result
// arrives as a state change that zar_state() shows (poll it every frame; it is a short lock + memcpy). The game's own routines are only ever called by the mod itself, on the game's main thread.
//
// THE KEY. zar_state() never contains the session key. zar_host_key() copies it for DISPLAY (the host's own panel); it must never be passed to the game's text routines, written to a log or
// sent anywhere. The mod scrubs the key from its own logs; an overlay that draws it must do so only on the host's own screen, on request ("show"), masked by default.
#ifndef ZARAPI_H
#define ZARAPI_H
#include <stdint.h>

typedef enum ZarState {
    ZS_IDLE = 0,            // nothing running; zar_host / zar_join allowed (when zar_state().screen_ok)
    ZS_FAILED,              // idle after a failure: fail / err say why (cleared by the next zar_host / zar_join)
    ZS_STARTING_HOST,       // zar_host accepted: listeners are being opened, the game is being told to host
    ZS_HOSTING_WAIT,        // hosting, no guest yet (players == 1)
    ZS_HOSTING,             // hosting with guests (players >= 2)
    ZS_CONNECTING,          // zar_join accepted: probing the host, control handshake, then the game's own join (cancel with zar_cancel / zar_leave)
    ZS_JOINED,              // joined as guest my_index (>= 1)
    ZS_LEAVING              // zar_leave (or a failure) is tearing the session down; becomes ZS_IDLE or ZS_FAILED
} ZarState;

typedef enum ZarFail {
    ZF_NONE = 0,
    ZF_UNREACHABLE,         // nothing answers on the host's address / control port
    ZF_WRONG_KEY,           // the host refused the key
    ZF_FULL,                // the host has no free guest slot
    ZF_VERSION,             // the game build is not the one the mod was written for (the mod is inactive)
    ZF_HOST_GONE,           // the host left / the connection was lost (after joining)
    ZF_CANCELLED,           // the player cancelled
    ZF_BUSY,                // the host is busy admitting another guest: try again in a few seconds
    ZF_BAD_ADDRESS,         // the address text is not usable
    ZF_BAD_KEY,             // the key text is not usable (1..64 printable characters, no space, no quote)
    ZF_BAD_PORT,            // the port is out of range (1..65535: one port per session)
    ZF_SCREEN,              // not allowed on this screen (host / join only on the start menu / globe)
    ZF_GAME_BUSY,           // the game itself is in a co-op session that this mod did not start (leave it in the game first)
    ZF_LISTEN,              // the game or the mod could not listen on the port (in use?)
    ZF_REJECTED,            // the host's game closed the connection at once (most likely a different game version)
    ZF_TIMEOUT,             // the host did not complete the connection in time
    ZF_WRONG_STATE,         // the call is not allowed in the current state (already hosting / connecting / leaving, nothing to leave ...)
    ZF_NOT_MENU,            // the mod is not running in role = menu
    ZF_INTERNAL,            // the mod could not set itself up (see its log)
    ZF_ENDED_IN_GAME,       // the session was ended from the game's own menu (host side)
    ZF_INCOMPATIBLE,        // stage 21: what answers on that port is not a compatible host (an older mod version, or another service)
    ZF_HOST_VERSION,        // stage 21: the host runs another mod protocol version ("host uses a different mod version")
    ZF_STEAM_UNAVAILABLE,   // stage 24 (mod 21.0): the Steam mode is not available (Steam not ready, a Steam function missing, steam = 0); err says which
    ZF_STEAM_LOBBY,         // stage 24: Steam could not create the lobby for hosting (err says why)
    ZF_STEAM_JOIN           // stage 24: joining through a Steam invite failed: Steam refused the lobby, the host did not answer, ... (err says why)
} ZarFail;

#define ZAR_MAX_PLAYERS 8
#define ZAR_MAX_CAND 8
typedef struct ZarPlayer { int present; int index; int is_me; int latency_ms; char name[40]; } ZarPlayer;   // index 0 = host, 1..7 = guest n; latency_ms -1 = unknown
typedef struct ZarSnapshot {
    uint32_t seq;                       // increments on every change (state, roster, error)
    int state;                          // ZarState
    int fail;                           // ZarFail of the last failure (meaningful in ZS_FAILED; kept until the next zar_host / zar_join)
    char err[160];                      // text for fail / the last refusal, "" if none (never contains the key)
    int my_index;                       // 0 = host, >= 1 = guest number, -1 = none
    int players;                        // players in the session, host included (0 when idle)
    ZarPlayer roster[ZAR_MAX_PLAYERS];  // by index
    int game_port;                      // hosting / joined: THE port of the session (the only one a host must forward; stage 21)
    int lan;                            // hosting: 1 = other PCs may connect
    char peer[64];                      // joined / connecting: the host address as given
    int n_cand; char cand[ZAR_MAX_CAND][48];   // hosting: "a.b.c.d:port" strings other players can type (127.0.0.1 only when not lan)
    int screen_ok;                      // 1 = host / join may start now (menu-type screen, game not in a session of its own)
    int64_t screen_mode;                // the game's screen mode word (0 / 4 = menu-type, 2 = battle / planning), -1 = unknown
    int game_phase;                     // the game's own co-op phase byte (0 none, 1 waiting, 2 connected), -1 = unknown
    int has_key;                        // a session key is set (host: the key being used)
    int modified;                       // this process has played a modified session: Steam leaderboard uploads are blocked until the game is restarted
    int ready;                          // 1 = the API works (role menu, game version verified, main-thread hook installed)
    int saved_has_key; char saved_last_host[64];   // zar.ini values for prefilling the panel (the key itself: zar_saved_key)
    int frame_gap_max_ms;               // diagnostics: longest gap between two game frames since the last zar_stall_reset (-1 = none yet)
    // stage 24 (mod 21.0): the Steam mode
    int steam_avail;                    // 1 = "Host with Steam" can be used now (all Steam functions verified); steam_why says why not otherwise
    char steam_why[120];
    int steam_mode;                     // 0 = a direct session (or none), 1 = hosting with Steam, 2 = joined through Steam
    int steam_overlay;                  // 1 = the Steam overlay is available (the invite dialog can open)
    int steam_members;                  // hosting with Steam: members of the lobby, host included
    int steam_streams;                  // tunnel streams open (diagnostics)
    char steam_status[120];             // one line for the panel: what the Steam part is doing ("lobby open", "joining the lobby", ...)
} ZarSnapshot;

#ifdef __cplusplus
extern "C" {
#endif
// Each returns ZF_NONE (0) = accepted (result arrives as a state change) or a ZarFail refusal code; the refusal text is also in zar_state().err.
int zar_host(int game_port, int allow_other_pcs, const char *key /* NULL or "" = the mod makes one up */);
int zar_join(const char *host_address /* "a.b.c.d", "name", "a.b.c.d:port" (default port 27015) */, const char *key);
int zar_host_steam(void);       // stage 24: host through Steam: the mod's public listener stays on 127.0.0.1 (NO public port), a Steam lobby (max 8) is created and the Steam invite dialog opens; no password
int zar_steam_invite(void);      // stage 24: hosting with Steam: open the Steam invite dialog again
int zar_leave(void);          // hosting / joined / connecting (= cancel) -> back to idle; during a battle it is the game's own "leave co-op" (see runtime-role.md)
int zar_cancel(void);         // only while ZS_CONNECTING; state becomes ZS_FAILED(ZF_CANCELLED)
void zar_state(ZarSnapshot *out);
int zar_host_key(char *out, int cap);                 // copies the current session key for DISPLAY; returns its length (0 = none). Never log / send / pass to a game text routine.
int zar_saved_key(char *out, int cap);                // the key remembered in zar.ini (prefill), returns its length
int zar_key_valid(const char *key);                   // 1 = usable
int zar_address_valid(const char *addr, char *why, int cap);
void zar_generate_key(char *out, int cap);            // a random 12-character key from an unambiguous alphabet (cap >= 13)
void zar_stall_reset(void);                           // diagnostics: restart the main-thread timing (frame gaps, time spent inside the game's host / join / leave calls)
void zar_stall_stats(int *frames, int *gap_max_ms, int *action_max_ms);
#ifdef __cplusplus
}
#endif
#endif
