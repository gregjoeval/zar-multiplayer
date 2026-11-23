// gameaddr.h - the ONE place the mod gets every game-specific address, code window and constant from: the header retarget generates for the exe the mod is built against.
// Replace gameaddr.generated.h (copy it from the retarget output folder) when the game updates. Nothing else in the sources contains such a literal (see retarget\README.md).
#ifndef GAMEADDR_H
#define GAMEADDR_H
#include "gameaddr.generated.h"
#endif
