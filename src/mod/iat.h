// iat.h (stage 23, mod 20.0) - lookup and patching of one import slot of a module's own import table (data only, never code). Moved out of zarhook.c unchanged so that the offline harness can run the production functions.
// Users: the GetCommandLine slots (args_install), the leaderboard upload guard (leaderboard_hook_install), and - through its own verified variant so_iat_slot / so_install in steamobs_win.h - the 19 Steam logging slots.
// Slot ownership (checked by test\steamobs-harness.c, H9): the three users patch DISJOINT slots (KERNEL32 GetCommandLineW / A; steam_api64 UploadLeaderboardScore; the 19 steam_api64 slots of SO_SLOTS). Nothing is chained through a slot two users share.
#ifndef IAT_H
#define IAT_H
#include <windows.h>
#include <string.h>
static void **iat_slot(HMODULE mod, const char *dll, const char *func) {
    unsigned char *b = (unsigned char *)mod; IMAGE_DOS_HEADER *dos = (IMAGE_DOS_HEADER *)b; IMAGE_NT_HEADERS64 *nt = (IMAGE_NT_HEADERS64 *)(b + dos->e_lfanew);
    IMAGE_DATA_DIRECTORY *d = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!d->VirtualAddress) return NULL;
    for (IMAGE_IMPORT_DESCRIPTOR *id = (IMAGE_IMPORT_DESCRIPTOR *)(b + d->VirtualAddress); id->Name; id++) {
        if (_stricmp((const char *)(b + id->Name), dll)) continue;
        IMAGE_THUNK_DATA64 *ot = (IMAGE_THUNK_DATA64 *)(b + (id->OriginalFirstThunk ? id->OriginalFirstThunk : id->FirstThunk)), *ft = (IMAGE_THUNK_DATA64 *)(b + id->FirstThunk);
        for (; ot->u1.AddressOfData; ot++, ft++) {
            if (IMAGE_SNAP_BY_ORDINAL64(ot->u1.Ordinal)) continue;
            IMAGE_IMPORT_BY_NAME *nm = (IMAGE_IMPORT_BY_NAME *)(b + ot->u1.AddressOfData);
            if (!strcmp((const char *)nm->Name, func)) return (void **)&ft->u1.Function;
        }
    }
    return NULL;
}
static int iat_patch(void **slot, void *newf, void **old) {
    DWORD op; if (!VirtualProtect(slot, sizeof *slot, PAGE_READWRITE, &op)) return 0;
    *old = *slot; *slot = newf; VirtualProtect(slot, sizeof *slot, op, &op); return 1;
}
#endif
