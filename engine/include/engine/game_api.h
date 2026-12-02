#ifndef ENGINE_GAME_API_H
#define ENGINE_GAME_API_H
#include <stdbool.h>
#include <stddef.h>
#include "engine/ecs.h"
#include "engine/project.h"
#include "engine/terrain.h"

// The contract between a game and whatever runs it.
//
// A game is a set of functions in a GameAPI table, handed out by Game_GetAPI(). Two kinds
// of host run it, and the game cannot tell them apart except by 'in_editor':
//
//   - the game's own small program (a shipped build), with the game linked straight in
//   - the editor's Play mode, with the game built as a separate library (heroes_game.so /
//     .dll) that the editor loads, and loads again whenever the code is rebuilt
//
// HOT RELOAD RULES. The host owns the game's state: a block of 'state_size' bytes, zeroed
// before start(). When the code is rebuilt mid-play, the old library is unloaded and the
// new one gets the SAME block through reloaded(). So:
//   - keep everything in the state block (no global or static variables that matter)
//   - never keep pointers into the library itself in the state: no function pointers, and
//     no string literals (copy text into arrays). They point at unloaded code afterwards.
//   - if 'state_size' changes, the host cannot keep the old state and restarts the session.
// Pointers to engine objects (the terrain, entities in the World) are fine: the engine
// is not reloaded.
//
// COMPONENT TYPES. A game lists its component types (reflected structs, see reflect.h) in
// 'types'. The host copies them into the engine (Reflect_Own) and registers them in its
// World, so the editor can show and add them, scene files keep them, and a rebuild that
// changes a struct carries existing data over field by field. In start(), find the ids
// by name: World_FindComponent(host->world, "Health"). Do not register them yourself.

#define GAME_API_VERSION 2

#if defined(_WIN32)
    #define GAME_EXPORT __declspec(dllexport)
#else
    #define GAME_EXPORT __attribute__((visibility("default")))
#endif

typedef struct GameHost {
    int       api_version;      // GAME_API_VERSION of the host
    bool      in_editor;
    Project  *project;
    Terrain  *terrain;          // the level being played (a copy, in the editor)
    World    *world;            // fresh for each session
    int       width, height;    // pixels the game draws into this frame
    void    (*quit)(void);      // leave the game: the program ends, or the editor stops Play
} GameHost;

typedef struct GameAPI {
    int         api_version;    // GAME_API_VERSION the game was built with
    const char *name;
    size_t      state_size;
    void (*start)(void *state, GameHost *host);              // a new session; state is zeroed
    void (*update)(void *state, GameHost *host, float dt);
    void (*draw)(void *state, GameHost *host);               // the whole frame (target already bound)
    void (*stop)(void *state, GameHost *host);               // the session ends
    void (*reloaded)(void *state, GameHost *host);           // new code, same state (may be NULL)
    const TypeInfo *const *types;                            // the game's component types, NULL-terminated (may be NULL)
} GameAPI;

typedef const GameAPI *(*GameGetAPIFn)(void);
#define GAME_GET_API_SYMBOL "Game_GetAPI"

// Hosts: copy the game's component types into the engine (call once each time the code is
// loaded, before loading scenes that use them) and, if w is not NULL, register them in w
// and bring w's existing components up to the newest descriptions.
void Game_ApplyTypes(const GameAPI *api, World *w);

// Every game defines this once.
GAME_EXPORT const GameAPI *Game_GetAPI(void);

#endif
