// fakesteam.h (stage 24, development only) - a fake Steam for the offline harness: N nodes ("PCs") in one process sharing one fake network.
// It models the Steam behaviour the tunnel relies on, AS BELIEVED (not as proven): lobbies with members and data, manual-dispatch callbacks, ISteamNetworkingMessages with
// per-user sessions that must be accepted by the receiver, reliable ordered delivery, a configurable one-way delay, a message size limit, a send buffer limit, session failure on peer loss.
// Every belief that a real test with two accounts could contradict is a switch here, so a wrong belief found later becomes a new test, not a new design.
#ifndef FAKESTEAM_H
#define FAKESTEAM_H
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "../mod/steamnet.h"

#define FS_NODES 10
#define FS_LOBBIES 8
#define FS_CBQ 512
#define FS_MAXKV 4
typedef struct FsMsg { uint64_t from; uint8_t *d; uint32_t n; int ch; int64_t due; int used; } FsMsg;
typedef struct { int32_t id; uint8_t b[704]; int32_t cub; int64_t due; } FsCb;
typedef struct { uint64_t id; int used; uint64_t owner; uint64_t members[FS_NODES]; int nm; char k[FS_MAXKV][16], v[FS_MAXKV][16]; int type, max, joinable; } FsLobby;
typedef struct FsNode {
    int used, alive; uint64_t id; int idx;
    FsCb cbq[FS_CBQ]; int cbr, cbw;            // all callbacks in order; "available" = due <= now
    uint8_t cur[704]; int cur_out;            // the callback the game holds (GetNextCallback returned it, FreeLastCallback not yet called)
    FsMsg inbox[1024]; int ninbox;
    uint64_t accepted[FS_NODES]; int nacc; uint64_t requested_lobbies[FS_NODES]; int nreq;
    uint64_t sess_with[FS_NODES]; int nsess;      // sessions this node knows about (for failure callbacks)
    uint64_t in_lobby; uint64_t calls[8]; uint64_t call_lobby[8]; int ncalls;
    uint64_t n_send_ok, n_send_fail, n_recv; int bad_free;   // bad_free: FreeLastCallback without a current callback (a real Steam would misbehave)
    int main_thread_violations;
} FsNode;
typedef struct Fs {
    FsNode n[FS_NODES]; FsLobby L[FS_LOBBIES]; int64_t now; int delay_ms; uint32_t max_msg, sendbuf; int implicit_accept, req_data_fails, req_data_silent, create_fails;
    uint64_t next_call, next_lobby; uint32_t pending_to[FS_NODES][FS_NODES];   // bytes sent but not yet delivered
    uint64_t total_msgs; uint32_t max_msg_seen, max_pending;
} Fs;
static Fs *FS;
static uint64_t fs_sid(int i) { return 0x0110000100000000ull | (uint64_t)(0x1000 + i * 7); }
static FsNode *fs_node(uint64_t id) { for (int i = 0; i < FS_NODES; i++) if (FS->n[i].used && FS->n[i].id == id) return &FS->n[i]; return NULL; }
static void fs_init(Fs *f) { memset(f, 0, sizeof *f); FS = f; f->max_msg = 512 * 1024; f->sendbuf = 512 * 1024; f->next_call = 0xA000000000001000ull; f->next_lobby = 0x0186000000002000ull; for (int i = 0; i < FS_NODES; i++) { f->n[i].used = 1; f->n[i].alive = 1; f->n[i].id = fs_sid(i); f->n[i].idx = i; } }
static void fs_push(FsNode *n, int id, const void *b, int cub, int64_t delay) {
    if (((n->cbw + 1) % FS_CBQ) == n->cbr) return;      // full: dropped (a test never gets near)
    FsCb *c = &n->cbq[n->cbw]; memset(c, 0, sizeof *c); c->id = id; c->cub = cub; if (cub > 0) memcpy(c->b, b, (size_t)cub > sizeof c->b ? sizeof c->b : (size_t)cub); c->due = FS->now + delay; n->cbw = (n->cbw + 1) % FS_CBQ;
}
static FsLobby *fs_lobby(uint64_t id) { for (int i = 0; i < FS_LOBBIES; i++) if (FS->L[i].used && FS->L[i].id == id) return &FS->L[i]; return NULL; }
static int fs_is_member(FsLobby *l, uint64_t id) { for (int i = 0; i < l->nm; i++) if (l->members[i] == id) return 1; return 0; }
// ---- the flat-API-like calls (all take the node as ud)
static uint64_t fsa_self(void *ud) { return ((FsNode *)ud)->id; }
static uint64_t fsa_create(void *ud, int type, int max) {
    FsNode *n = (FsNode *)ud; if (FS->create_fails) return 0;
    FsLobby *l = NULL; for (int i = 0; i < FS_LOBBIES; i++) if (!FS->L[i].used) { l = &FS->L[i]; break; } if (!l) return 0;
    memset(l, 0, sizeof *l); l->used = 1; l->id = FS->next_lobby++; l->owner = n->id; l->members[l->nm++] = n->id; l->type = type; l->max = max; l->joinable = 1; n->in_lobby = l->id;
    uint64_t call = FS->next_call++; uint8_t r[16]; memset(r, 0, sizeof r); sn_wr32(r, 1); sn_wr64(r + 8, l->id);
    n->calls[n->ncalls % 8] = call; n->call_lobby[n->ncalls % 8] = l->id; n->ncalls++;
    uint8_t cc[16]; sn_wr64(cc, call); sn_wr32(cc + 8, 513); sn_wr32(cc + 12, 16);
    fs_push(n, SNCB_CALL_DONE, cc, 16, 1);
    uint8_t en[24]; memset(en, 0, sizeof en); sn_wr64(en, l->id); sn_wr32(en + 12, 0); sn_wr32(en + 16, 1); fs_push(n, SNCB_LOBBY_ENTER, en, 24, 1);
    uint8_t du[24]; memset(du, 0, sizeof du); sn_wr64(du, l->id); sn_wr64(du + 8, l->id); du[16] = 1; fs_push(n, SNCB_LOBBY_DATA, du, 24, 1);
    return call;
}
static uint64_t fsa_join(void *ud, uint64_t lobby) {
    FsNode *n = (FsNode *)ud; FsLobby *l = fs_lobby(lobby); uint64_t call = FS->next_call++;
    uint8_t cc[16]; sn_wr64(cc, call); sn_wr32(cc + 8, 504); sn_wr32(cc + 12, 24); fs_push(n, SNCB_CALL_DONE, cc, 16, 1);
    uint8_t en[24]; memset(en, 0, sizeof en); sn_wr64(en, lobby);
    if (!l || !l->joinable || l->nm >= l->max) { sn_wr32(en + 16, l ? 4 : 2); fs_push(n, SNCB_LOBBY_ENTER, en, 24, 1); return call; }
    sn_wr32(en + 16, 1); fs_push(n, SNCB_LOBBY_ENTER, en, 24, 1);
    uint8_t du[24]; memset(du, 0, sizeof du); sn_wr64(du, lobby); sn_wr64(du + 8, lobby); du[16] = 1; fs_push(n, SNCB_LOBBY_DATA, du, 24, 2);
    l->members[l->nm++] = n->id; n->in_lobby = lobby;
    for (int i = 0; i < l->nm; i++) { FsNode *m = fs_node(l->members[i]); if (!m) continue; uint8_t ch[32]; memset(ch, 0, sizeof ch); sn_wr64(ch, lobby); sn_wr64(ch + 8, n->id); sn_wr64(ch + 16, n->id); sn_wr32(ch + 24, 1); fs_push(m, SNCB_LOBBY_CHAT, ch, 32, 2); }
    return call;
}
static void fs_remove_member(FsLobby *l, uint64_t id, int state) {
    int k = -1; for (int i = 0; i < l->nm; i++) if (l->members[i] == id) k = i; if (k < 0) return;
    for (int i = k; i + 1 < l->nm; i++) l->members[i] = l->members[i + 1]; l->nm--;
    FsNode *gone = fs_node(id); if (gone) gone->in_lobby = 0;
    for (int i = 0; i < l->nm; i++) { FsNode *m = fs_node(l->members[i]); if (!m) continue; uint8_t ch[32]; memset(ch, 0, sizeof ch); sn_wr64(ch, l->id); sn_wr64(ch + 8, id); sn_wr64(ch + 16, id); sn_wr32(ch + 24, (uint32_t)state); fs_push(m, SNCB_LOBBY_CHAT, ch, 32, 1); }
    if (l->owner == id && l->nm > 0) l->owner = l->members[0];
    if (l->nm == 0) l->used = 0;
}
static void fsa_leave(void *ud, uint64_t lobby) { FsNode *n = (FsNode *)ud; FsLobby *l = fs_lobby(lobby); if (l) fs_remove_member(l, n->id, 2); }
static int fsa_set_data(void *ud, uint64_t lobby, const char *k, const char *v) {
    FsNode *n = (FsNode *)ud; FsLobby *l = fs_lobby(lobby); if (!l || l->owner != n->id) return 0;
    for (int i = 0; i < FS_MAXKV; i++) if (!strcmp(l->k[i], k)) { snprintf(l->v[i], 16, "%s", v); return 1; }
    for (int i = 0; i < FS_MAXKV; i++) if (!l->k[i][0]) { snprintf(l->k[i], 16, "%s", k); snprintf(l->v[i], 16, "%s", v); return 1; } return 0;
}
static int fsa_get_data(void *ud, uint64_t lobby, const char *k, char *out, int cap) {
    FsNode *n = (FsNode *)ud; FsLobby *l = fs_lobby(lobby); if (!l) return 0;
    int vis = fs_is_member(l, n->id); for (int i = 0; i < n->nreq; i++) if (n->requested_lobbies[i] == lobby) vis = 1; if (!vis) return 0;
    for (int i = 0; i < FS_MAXKV; i++) if (!strcmp(l->k[i], k)) { snprintf(out, (size_t)cap, "%s", l->v[i]); return (int)strlen(out); } return 0;
}
static int fsa_request_data(void *ud, uint64_t lobby) {
    FsNode *n = (FsNode *)ud; FsLobby *l = fs_lobby(lobby);
    if (FS->req_data_silent) return 1;                                   // Steam never answers (a belief that could be wrong)
    uint8_t du[24]; memset(du, 0, sizeof du); sn_wr64(du, lobby); sn_wr64(du + 8, lobby);
    if (l && !FS->req_data_fails) { du[16] = 1; if (n->nreq < FS_NODES) n->requested_lobbies[n->nreq++] = lobby; }
    fs_push(n, SNCB_LOBBY_DATA, du, 24, 3); return 1;
}
static int fsa_joinable(void *ud, uint64_t lobby, int on) { FsLobby *l = fs_lobby(lobby); if (l) l->joinable = on; (void)ud; return l != NULL; }
static int fsa_nmem(void *ud, uint64_t lobby) { (void)ud; FsLobby *l = fs_lobby(lobby); return l ? l->nm : 0; }
static uint64_t fsa_member(void *ud, uint64_t lobby, int i) { (void)ud; FsLobby *l = fs_lobby(lobby); return l && i >= 0 && i < l->nm ? l->members[i] : 0; }
static uint64_t fsa_owner(void *ud, uint64_t lobby) { (void)ud; FsLobby *l = fs_lobby(lobby); return l ? l->owner : 0; }
static int fsa_overlay(void *ud) { (void)ud; return 1; }
static int fs_invites;
static void fsa_invite(void *ud, uint64_t lobby) { (void)ud; (void)lobby; fs_invites++; }
static void fs_session_note(FsNode *n, uint64_t other) { for (int i = 0; i < n->nsess; i++) if (n->sess_with[i] == other) return; if (n->nsess < FS_NODES) n->sess_with[n->nsess++] = other; }
static int fs_acc(FsNode *n, uint64_t from) { for (int i = 0; i < n->nacc; i++) if (n->accepted[i] == from) return 1; return 0; }
static int fsa_send(void *ud, uint64_t peer, const void *d, uint32_t n, int flags, int ch) {
    FsNode *me = (FsNode *)ud; FsNode *to = fs_node(peer); (void)flags;
    if (!to || !to->alive) { me->n_send_fail++; return 3; }
    if (n > FS->max_msg) { me->n_send_fail++; return 8; }
    if (FS->pending_to[me->idx][to->idx] + n > FS->sendbuf) { me->n_send_fail++; return 25; }
    int first = 1; for (int i = 0; i < me->nsess; i++) if (me->sess_with[i] == peer) first = 0;
    if (first) { fs_session_note(me, peer); fs_session_note(to, me->id); uint8_t id[136]; memset(id, 0, sizeof id); sn_wr32(id, 16); sn_wr32(id + 4, 8); sn_wr64(id + 8, me->id); fs_push(to, SNCB_SESS_REQ, id, 136, FS->delay_ms); }
    if (to->ninbox >= 1024) { me->n_send_fail++; return 25; }
    FsMsg *m = &to->inbox[to->ninbox++]; m->from = me->id; m->d = (uint8_t *)malloc(n ? n : 1); memcpy(m->d, d, n); m->n = n; m->ch = ch; m->due = FS->now + FS->delay_ms; m->used = 1;
    FS->pending_to[me->idx][to->idx] += n; if (FS->pending_to[me->idx][to->idx] > FS->max_pending) FS->max_pending = FS->pending_to[me->idx][to->idx]; me->n_send_ok++; FS->total_msgs++; if (n > FS->max_msg_seen) FS->max_msg_seen = n;
    if (!fs_acc(me, to->id) && me->nacc < FS_NODES) me->accepted[me->nacc++] = to->id;      // the side that starts a session accepts its replies implicitly
    return 1;
}

static int fsa_poll(void *ud, int ch, SnRxFn fn, void *ctx, int max) {
    FsNode *me = (FsNode *)ud; int got = 0;
    for (int i = 0; i < me->ninbox && got < max;) {
        FsMsg *m = &me->inbox[i];
        if (m->ch != ch || m->due > FS->now || !fs_acc(me, m->from)) { i++; continue; }
        uint8_t *d = m->d; uint32_t n = m->n; uint64_t from = m->from; FsNode *s = fs_node(from); if (s) { if (FS->pending_to[s->idx][me->idx] >= n) FS->pending_to[s->idx][me->idx] -= n; }
        memmove(&me->inbox[i], &me->inbox[i + 1], (size_t)(me->ninbox - i - 1) * sizeof(FsMsg)); me->ninbox--;
        fn(ctx, from, d, n); free(d); got++; me->n_recv++;
    }
    return got;
}
static int fsa_accept(void *ud, uint64_t peer) { FsNode *me = (FsNode *)ud; if (!fs_acc(me, peer) && me->nacc < FS_NODES) me->accepted[me->nacc++] = peer; return fs_node(peer) != NULL; }
static int fsa_close(void *ud, uint64_t peer) { FsNode *me = (FsNode *)ud; for (int i = 0; i < me->nacc; i++) if (me->accepted[i] == peer) { me->accepted[i] = me->accepted[--me->nacc]; break; } for (int i = 0; i < me->nsess; i++) if (me->sess_with[i] == peer) { me->sess_with[i] = me->sess_with[--me->nsess]; break; } return 1; }
static int fsa_apires(void *ud, uint64_t call, void *buf, int cap, int expected) {
    FsNode *me = (FsNode *)ud; (void)expected;
    for (int i = 0; i < 8; i++) if (me->calls[i] == call && call) { uint8_t r[16]; memset(r, 0, sizeof r); sn_wr32(r, 1); sn_wr64(r + 8, me->call_lobby[i]); memcpy(buf, r, (size_t)cap < 16 ? (size_t)cap : 16); return 1; }
    return 0;
}
static size_t fsa_peek(void *ud, void *dst, const void *src, size_t n) { (void)ud; if (!src) return 0; memcpy(dst, src, n); return n; }
static SnSteam fs_table(FsNode *n) {
    SnSteam s; memset(&s, 0, sizeof s); s.ud = n; s.self_id = fsa_self; s.create_lobby = fsa_create; s.join_lobby = fsa_join; s.leave_lobby = fsa_leave; s.set_lobby_data = fsa_set_data; s.get_lobby_data = fsa_get_data;
    s.request_lobby_data = fsa_request_data; s.set_joinable = fsa_joinable; s.num_members = fsa_nmem; s.member_by_index = fsa_member; s.owner = fsa_owner; s.overlay_enabled = fsa_overlay; s.invite_dialog = fsa_invite;
    s.send = fsa_send; s.poll = fsa_poll; s.accept = fsa_accept; s.close = fsa_close; s.api_result = fsa_apires; s.peek = fsa_peek; return s;
}
// ---- manual dispatch as the game uses it: RunFrame / GetNextCallback / FreeLastCallback
static uint8_t fs_orig_next(void *ud, int32_t pipe, void *msg) {
    FsNode *n = (FsNode *)ud; (void)pipe;
    if (n->cbr == n->cbw) return 0; FsCb *c = &n->cbq[n->cbr]; if (c->due > FS->now) return 0;
    if (n->cur_out) n->bad_free++;       // the previous callback was never freed
    memcpy(n->cur, c->b, sizeof n->cur); uint8_t *m = (uint8_t *)msg; sn_wr32(m, 1); sn_wr32(m + 4, (uint32_t)c->id); uint8_t *pp = n->cur; memcpy(m + 8, &pp, sizeof pp); sn_wr32(m + 16, (uint32_t)c->cub);
    n->cbr = (n->cbr + 1) % FS_CBQ; n->cur_out = 1; return 1;
}
static void fs_orig_free(void *ud, int32_t pipe) { FsNode *n = (FsNode *)ud; (void)pipe; if (!n->cur_out) n->bad_free++; n->cur_out = 0; }
// a PC dies: its lobby membership ends (disconnect), its sessions fail on the other side, its messages stop
static void fs_kill(int idx) {
    FsNode *k = &FS->n[idx]; k->alive = 0;
    for (int i = 0; i < FS_LOBBIES; i++) if (FS->L[i].used && fs_is_member(&FS->L[i], k->id)) fs_remove_member(&FS->L[i], k->id, 4);
    for (int i = 0; i < FS_NODES; i++) { FsNode *o = &FS->n[i]; if (!o->alive || o == k) continue; for (int j = 0; j < o->nsess; j++) if (o->sess_with[j] == k->id) { uint8_t b[696]; memset(b, 0, sizeof b); sn_wr32(b, 16); sn_wr32(b + 4, 8); sn_wr64(b + 8, k->id); sn_wr32(b + 176, 5); sn_wr32(b + 180, 4001); fs_push(o, SNCB_SESS_FAIL, b, 696, 2); } }
}
#endif
