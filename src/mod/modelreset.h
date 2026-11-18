// modelreset.h (stage 18) - pure (no Windows API): ONE function that puts every per-session MODEL of the mod back to its process-start state, so that a second session in the same process
// (role menu: host -> leave -> join -> leave -> host ...) behaves exactly like the first one in a fresh process. zarhook.c / runtime.h call it with the real globals between sessions;
// test\tests_s18.inc calls it with test instances and checks "second session == fresh process" through the relay / pool / plan / cursor / notice models.
//
// What it covers (see analysis\runtime-role.md for the full audit list of everything else, which is OS state: sockets, threads, game memory):
//   relay (frame assemblers, cached Hello / Where / Rules / Plan, held frames, merge flags, hash rings, sequence numbers, the merged-sequence map, Ready gating, planning edit counters,
//          extra guests' loadouts, the frozen loadout decision, the cursor hub, the latency table, stall counters), host IO queues, session table (guest indexes, control / data links, key,
//          roster-sent cache, guest-1 timer), the negotiation table (latched pool3 / plan3 modes live in the glue's flags), pool3 tracker (pool images, nest / tick flags, counters, broken latch),
//          guest receive side (foreign-command ring, origin / loadout / Start state, deferred Menu_Off releases), the guest's control state, notices (queue, merged bursts, shown times,
//          roster summary, latency table), cursor display table, the host's frozen loadout decision.
// What it deliberately does NOT touch: the leaderboard "modified" latch (sticky for the process on purpose: a queued score of a modified battle can be uploaded after the session is left),
//   the fault latches of the cursor / message features (a feature that faulted stays off for the process), code-verification results.
#ifndef MODELRESET_H
#define MODELRESET_H
#include "relay.h"
#include "session.h"
#include "pool3.h"
#include "notice.h"

typedef struct ModelSet {
    Relay *R; HostIO *hio; Session *S; P3 *p3; P3Neg *neg; GRx *rx; GCtl *gctl; Ntc *ntc; CurDisp *disp; P3Lo *fz_lo; int *fz_ok;
} ModelSet;
typedef struct ModelCfg {
    int role;                                   // ROLE_HOST / ROLE_GUEST for the coming session, ROLE_MENU (or anything) when resetting to idle
    const char *key;                            // the session key, NUL-terminated (the session table and the notice name filter use it); NULL = none
    void (*relay_logf)(void *, const char *, ...);
    int (*io_rr)(void *, char *, int, int *); int (*io_rs)(void *, const char *, int, int *); void (*io_egx)(void *, int, const uint8_t *, uint32_t);
    SessEnv se; int game_port, data_port;
    int notices_on; int cursor_selftest;
    void (*grx_logf)(const char *fmt, ...); void (*grx_dumpf)(const char *, const uint8_t *, uint32_t);
    void (*gctl_cur_cb)(void *, int, int, int, float, float);
} ModelCfg;
static void models_reset(ModelSet *m, const ModelCfg *c) {
    // host side
    relay_free(m->R); relay_init(m->R, NULL, NULL, c->relay_logf);
    hio_free(m->hio); hio_init(m->hio, m->R, NULL, c->io_rr, c->io_rs, c->io_egx);
    sess_init(m->S, &c->se, (const uint8_t *)(c->key ? c->key : ""), c->key ? strlen(c->key) : 0); m->S->game_port = c->game_port; m->S->data_port = c->data_port;
    memset(m->neg, 0, sizeof *m->neg);
    memset(m->fz_lo, 0, sizeof *m->fz_lo); *m->fz_ok = 0;
    // guest side
    rb_free(&m->rx->in.b); rb_free(&m->rx->outq); memset(m->rx, 0, sizeof *m->rx); m->rx->logf = c->grx_logf; m->rx->dumpf = c->grx_dumpf;
    memset(m->gctl, 0, sizeof *m->gctl); m->gctl->cur_cb = c->gctl_cur_cb;
    // pool3: keep the glue's environment hooks and the strictness, drop everything else (images, counters, the broken latch)
    { P3Env e = m->p3->env; int len = m->p3->lenient; memset(m->p3, 0, sizeof *m->p3); m->p3->env = e; m->p3->lenient = len; }
    // notices / cursors
    ntc_init(m->ntc, c->role, c->key); m->ntc->enabled = c->notices_on;
    disp_init(m->disp, CUR_LIM_DEFAULT); m->disp->selftest = c->cursor_selftest;
}
#endif
