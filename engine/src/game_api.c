#include "engine/game_api.h"
#include "engine/log.h"

// What hosts do with a game's component types (see game_api.h)

void Game_ApplyTypes(const GameAPI *api, World *w) {
    if (!api || !api->types) return;
    for (int i = 0; api->types[i]; i++) {
        const TypeInfo *owned = Reflect_Own(api->types[i]);
        if (!owned) { Log_Error("Game type %d could not be registered", i); continue; }
        if (w && World_FindComponent(w, owned->name) == COMPONENT_NONE) World_RegisterComponent(w, owned);
    }
    if (w) World_UpdateTypes(w);
}
