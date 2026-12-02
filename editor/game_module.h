#ifndef EDITOR_GAME_MODULE_H
#define EDITOR_GAME_MODULE_H
#include <stdbool.h>
#include "engine/game_api.h"

// A game library (heroes_game.so / .dll) loaded into the editor.
//
// The file is copied before loading, so the build can overwrite the original while this
// copy is in use, and a rebuilt library can be loaded next to the old one before the old
// one is let go (hot reload swaps them without a moment with no game code).
typedef struct {
    void          *handle;
    const GameAPI *api;
    char           name[64];       // copied: the library's own text goes away when unloaded
    char           live_path[600]; // the copy in use
} GameModule;

bool GameModule_Load(GameModule *m, const char *path, const char *scratch_dir);
void GameModule_Unload(GameModule *m);
const char *GameModule_FileSuffix(void);   // ".so" or ".dll"

#endif
