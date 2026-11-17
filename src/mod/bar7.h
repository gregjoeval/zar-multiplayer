// bar7.h - stage 7: the battle ability bar of a guest must show that guest's OWN abilities. Pure logic (no Windows, no game memory):
// used by zarhook.c (in the game, with an Env that reads/writes the game's memory) and by test\ (with a model of the game's reconcile function).
//
// Background (stage7\analysis\bar-slot.md): the battle bar's slot list is a 7-byte array of main.Tool values at RVA 0x6b7dd7 (dd7..ddd). It is
// kept in step with the "mine" loadout levels (0x6b7b38) by FUN_14008bb20 ("reconcile"): slots whose loadout level is 0 are dropped, loadout
// items with level > 0 that are not on the bar are appended, and if the bar is full the item's LEVEL is zeroed (!). FUN_1402e62b0 (Start) and
// FUN_140234230 (ready_start, called from Start) call it right after the mine levels were copied from the Start text - on guest 2 those are guest 1's
// levels (`gitem`). The DLL replaces the mine slot with P_g2 afterwards, so the bar kept guest 1's slots. The fix: after the pool is installed, if the
// mine levels differ from what the game's Start used, run the game's own reconcile again (and put the levels back if it zeroed any: the levels are
// part of the pool image that all machines hold identically).
#ifndef BAR7_H
#define BAR7_H
#include <stdint.h>
#include <string.h>
#include <stdio.h>

#define BAR7_SLOTS 7
#define BAR7_LV 19
static const char *bar7_tool_name(unsigned t) {
    static const char *n[42] = { "None", "Police", "Sniper", "Mortar", "Garrison", "Nest", "Mine", "C4", "Detonate", "Bomber", "Firebomb", "Stungas", "Heli", "Corridor", "Hold",
                                 "SafeZone", "Paint", "Decoy", "CallArms", "APC", "Battleship", "GasMortar", "FireMortar", "Rally", "Bus", "Missile", "Howitzer", "MLRS", "Railgun",
                                 "Cure", "ChemMine", "Spikes", "Oil", "Napalm", "Medevac", "Dozer", "Tank", "Nuke", "Demolition", "SeekDestroy", "Cluster", "AC130" };
    return t < 42 ? n[t] : "?";
}
// the game's table 0x60b0c0: Loadout_Item k -> main.Tool (live values: 9,1,12,11,10,18,19,23,24,25,34,35,36,29,37,38,39,40,41)
static int bar7_item_of_tool(const uint8_t i2t[BAR7_LV], uint8_t tool) { for (int k = 0; k < BAR7_LV; k++) if (i2t[k] == tool) return k; return -1; }

// Format the bar as the player will see it: "BAR local=g2 slots{Police=3} stock{Police=60} check=OK". slots{Tool=level} in bar order; stock{Tool=charges} from the
// mine stock block (i2s: Loadout_Item -> Stock_Item). check=OK when every slot has a level > 0 and every level > 0 has a slot; otherwise stray{..} (slot without level)
// and/or missing{..} (level without slot) are listed. Returns the number of stray + missing entries.
static int bar7_fmt(char *o, size_t n, const char *role, const uint8_t slots[BAR7_SLOTS], const int64_t lv[BAR7_LV], const uint8_t i2t[BAR7_LV], const uint8_t i2s[BAR7_LV], const float *stock, int nstock) {
    size_t k = 0; int bad = 0, first;
    k += (size_t)snprintf(o + k, n - k, "BAR local=%s slots{", role);
    for (int i = 0, f = 1; i < BAR7_SLOTS && k + 60 < n; i++) {
        if (!slots[i]) continue;
        int it = bar7_item_of_tool(i2t, slots[i]);
        k += (size_t)snprintf(o + k, n - k, "%s%s=%lld", f ? "" : ",", bar7_tool_name(slots[i]), (long long)(it >= 0 ? lv[it] : -1)); f = 0;
    }
    k += (size_t)snprintf(o + k, n - k, "} stock{");
    for (int i = 0, f = 1; i < BAR7_SLOTS && k + 60 < n; i++) {
        if (!slots[i]) continue;
        int it = bar7_item_of_tool(i2t, slots[i]); double st = -1;
        if (it >= 0 && stock && i2s[it] < nstock) st = (double)stock[i2s[it]];
        k += (size_t)snprintf(o + k, n - k, "%s%s=%g", f ? "" : ",", bar7_tool_name(slots[i]), st); f = 0;
    }
    k += (size_t)snprintf(o + k, n - k, "}");
    first = 1;
    for (int i = 0; i < BAR7_SLOTS && k + 60 < n; i++) {
        if (!slots[i]) continue;
        int it = bar7_item_of_tool(i2t, slots[i]);
        if (it < 0 || lv[it] <= 0) { k += (size_t)snprintf(o + k, n - k, "%s%s", first ? " stray{" : ",", bar7_tool_name(slots[i])); first = 0; bad++; }
    }
    if (!first) k += (size_t)snprintf(o + k, n - k, "}");
    first = 1;
    for (int it = 0; it < BAR7_LV && k + 60 < n; it++) {
        if (lv[it] <= 0) continue;
        int on = 0; for (int i = 0; i < BAR7_SLOTS; i++) if (slots[i] == i2t[it]) on = 1;
        if (!on) { k += (size_t)snprintf(o + k, n - k, "%s%s", first ? " missing{" : ",", bar7_tool_name(i2t[it])); first = 0; bad++; }
    }
    if (!first) k += (size_t)snprintf(o + k, n - k, "}");
    snprintf(o + k, n - k, " check=%s", bad ? "MISMATCH" : "OK");
    return bad;
}

// ---- the repair step ----
typedef struct Bar7Env {
    void *ud;
    void (*rd_lv)(void *ud, int64_t out[BAR7_LV]);        // the mine slot's loadout levels (0x6b7b38)
    void (*wr_lv)(void *ud, const int64_t in[BAR7_LV]);
    void (*reconcile)(void *ud);                          // FUN_14008bb20
} Bar7Env;
// pre = the mine levels the game's own Start used (read before the pool was installed). Returns 0 = mine levels unchanged by the pool install (bar is already right,
// nothing done), 1 = reconcile run, levels untouched, 2 = reconcile run and it had zeroed a level (bar full): the levels were put back so the pool image is unchanged.
static int bar7_fix(const Bar7Env *e, const int64_t pre[BAR7_LV]) {
    int64_t cur[BAR7_LV], aft[BAR7_LV];
    e->rd_lv(e->ud, cur);
    if (!memcmp(cur, pre, sizeof cur)) return 0;
    e->reconcile(e->ud);
    e->rd_lv(e->ud, aft);
    if (memcmp(aft, cur, sizeof cur)) { e->wr_lv(e->ud, cur); return 2; }
    return 1;
}

// Offline model of FUN_14008bb20 (read from the decompile, see bar-slot.md): used only by the tests.
static void bar7_model_reconcile(uint8_t slots[BAR7_SLOTS], int64_t lv[BAR7_LV], const uint8_t i2t[BAR7_LV]) {
    int w = 0;
    for (int i = 0; i < BAR7_SLOTS; i++) {          // keep, in order, the slots whose item still has a level
        uint8_t b = slots[i]; if (!b) continue;
        int k = bar7_item_of_tool(i2t, b);
        if (k >= 0 && lv[k] > 0) slots[w++] = b;
    }
    for (int i = w; i < BAR7_SLOTS; i++) slots[i] = 0;
    for (int k = 0; k < BAR7_LV; k++) {             // append items with a level that are not on the bar; bar full => the level is zeroed
        if (lv[k] <= 0) continue;
        int on = 0; for (int i = 0; i < BAR7_SLOTS; i++) if (slots[i] == i2t[k]) on = 1;
        if (on) continue;
        int j = 0; while (j < BAR7_SLOTS && slots[j]) j++;
        if (j == BAR7_SLOTS) lv[k] = 0; else slots[j] = i2t[k];
    }
}
#endif
