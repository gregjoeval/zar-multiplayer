// sharesw.h - the money-sharing switch's one game-memory write, as pure logic over a base pointer (no Windows API; zarhook.c wraps it in __try and the main-thread hook, test\ runs it on a synthetic image).
//
// The HOST game keeps one record of "the guest's money" (0x6F2128) and a byte that says it is valid (0x6F212C, GA_G_SHARE_GUEST_VALID): set when an accepted guest edit carries a `money` line, cleared when planning ends (337A30).
// While it is set the host game's Refund All may hand money to "the guest" (a `gift` line no guest receives while the share lines are removed: the money would be lost and the Start gate gift <= max gtook could never open),
// it shows the "holds more than their share" notice, and writes the record into the Start text and the co-op save. With an extra guest joined the relay removes every `money` line of every guest edit (plan3.h), so
// nothing sets the byte any more, but a byte already set when the third player joins (guest 1 has been editing) stays set: shsw_step clears it, once per frame, while the relay says an extra guest is joined.
// Same as the game does itself at the end of planning: the byte is not restored afterwards, the record is simply "not known yet" and guest 1's next edit sets it again, as at the start of any planning phase.
// Verified like the mod's other game accesses: the code window that stores `money`, sets this byte to 1 and clears the saved-guest-money byte must be byte-identical to the build the mod was written for (FNV-1a over the
// window), the `mov byte [rip+rel32], 1` inside it must point at the cell, and the cell must hold 0 or 1. Anything else: the cell is never written (the text lines are still removed). Written value: 0, nothing else.
#ifndef SHARESW_H
#define SHARESW_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>
typedef struct { int state; uint64_t clears; } ShSw;      // state: 0 = not checked yet, 1 = verified, 2 = refused for good
typedef struct { const uint8_t *base; uint32_t win, win_len, cell, store_off; uint64_t win_fnv; uint64_t (*fnv)(const uint8_t *, size_t); } ShCell;
static int shsw_verify(const ShCell *c, char *why, size_t wn) {
    const uint8_t *w = c->base + c->win; uint64_t h = c->fnv(w, c->win_len);
    if (h != c->win_fnv) { snprintf(why, wn, "the code window of the guest-money store @rva 0x%x differs (fnv %016llx, expected %016llx)", (unsigned)c->win, (unsigned long long)h, (unsigned long long)c->win_fnv); return 0; }
    const uint8_t *i = w + c->store_off;      // C6 05 rel32 01 = mov byte [rip+rel32], 1
    int32_t rel = 0;
    if (c->store_off + 7 > c->win_len || i[0] != 0xC6 || i[1] != 0x05 || i[6] != 0x01) { snprintf(why, wn, "the store of the valid flag is not where it was"); return 0; }
    memcpy(&rel, i + 2, 4);
    if ((int64_t)c->win + (int64_t)c->store_off + 7 + rel != (int64_t)c->cell) { snprintf(why, wn, "the store of the valid flag does not point at rva 0x%x", (unsigned)c->cell); return 0; }
    uint8_t v = *(volatile const uint8_t *)(c->base + c->cell);
    if (v > 1) { snprintf(why, wn, "the flag holds %d (a flag is 0 or 1)", (int)v); return 0; }
    return 1;
}
// one frame of the main-thread hook. on = the relay says an extra guest is joined. Returns 1 = the byte was set and is cleared now, 0 = nothing to do, -1 = verification refused (once; why says why), -2 = refused earlier.
static int shsw_step(ShSw *s, const ShCell *c, int on, char *why, size_t wn) {
    if (s->state == 2) return -2;
    if (!on) return 0;
    if (s->state == 0) { if (!shsw_verify(c, why, wn)) { s->state = 2; return -1; } s->state = 1; }
    volatile uint8_t *p = (volatile uint8_t *)(c->base + c->cell);
    if (*p) { *p = 0; s->clears++; return 1; }
    return 0;
}
#endif
