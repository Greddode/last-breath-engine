#include "editor.h"
#include "build_runner.h"
#include "game_module.h"
#include "raygui.h"
#include "engine/log.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Play mode and hot reload.
//
// The project names its game library, the command that builds it and the folder its code
// lives in (project.json: game_module, game_build, game_source). The editor:
//   - loads the library when the project opens (if it has been built)
//   - on Play (F5), runs the game in the viewport on a COPY of the terrain and scene, so nothing the
//     game does changes the level being edited; Stop throws the copy away
//   - watches the code folder: a saved change starts a build in the background (if Auto
//     rebuild is on), and a library file that changed is loaded again, keeping the running
//     game's state (see the rules in engine/game_api.h)

#define DEFAULT_MODULE "build/game/heroes_game"
#define DEFAULT_BUILD  "cmake --build build --target heroes_game"
#define DEFAULT_SOURCE "game"

static GameModule mod;
static bool       mod_loaded;
static long       mod_time;               // modification time of the library we loaded
static long       seen_time;              // last time seen on disk (a write must settle first)

static bool       playing, quit_asked, start_after_build;
static GameHost   host;
static void      *state;
static size_t     state_size;

static bool       auto_rebuild = true;
static double     next_scan;
static long       source_sig = -1;        // sum of the code files' times and count
static char       status[160] = "No game library loaded";

static const char *setting(const char *key, const char *fallback) {
    return ed.has_project ? Project_GetString(&ed.project, key, fallback) : fallback;
}

static const char *module_path(void) {
    static char p[PROJECT_PATH_MAX * 2];
    snprintf(p, sizeof p, "%s", Project_Path(&ed.project, setting("game_module", DEFAULT_MODULE)));
    snprintf(p + strlen(p), sizeof p - strlen(p), "%s", GameModule_FileSuffix());
    return p;
}

static const char *scratch_dir(void) { return Project_Path(&ed.project, ".editor"); }

static long source_signature(void) {
    const char *dir = Project_Path(&ed.project, setting("game_source", DEFAULT_SOURCE));
    if (!DirectoryExists(dir)) return 0;
    FilePathList files = LoadDirectoryFilesEx(dir, ".c;.h", true);
    long sig = (long)files.count;
    for (unsigned i = 0; i < files.count; i++) sig += GetFileModTime(files.paths[i]) * 31 + (long)i;
    UnloadDirectoryFiles(files);
    return sig;
}

// ---------- Sessions ----------

static void quit_from_game(void) { quit_asked = true; }

static void session_start(void) {
    if (!mod_loaded || !ed.terrain) return;
    host = (GameHost){ .api_version = GAME_API_VERSION, .in_editor = true, .project = &ed.project,
                       .terrain = Terrain_Clone(ed.terrain), .world = ed.world ? World_Clone(ed.world) : World_Create(),
                       .quit = quit_from_game };
    state_size = mod.api->state_size;
    state = calloc(1, state_size);
    if (!host.terrain || !host.world || !state) {
        Log_Error("Play: out of memory");
        Terrain_Free(host.terrain); if (host.world) World_Destroy(host.world); free(state);
        state = NULL;
        return;
    }
    TerrainTool_ResetStroke();
    playing = true;
    quit_asked = false;
    mod.api->start(state, &host);
    Log_Info("Playing %s (F5 or Esc to stop)", mod.name);
}

static void session_end(bool call_stop) {
    if (!playing) return;
    if (call_stop && mod_loaded) mod.api->stop(state, &host);
    free(state);
    state = NULL;
    Terrain_Free(host.terrain);
    World_Destroy(host.world);
    host = (GameHost){ 0 };
    playing = false;
    EnableCursor();
    Log_Info("Stopped playing");
}

// ---------- Loading and reloading ----------

static void load_module(void) {
    const char *path = module_path();
    if (!FileExists(path)) {
        snprintf(status, sizeof status, "Not built yet");
        return;
    }
    GameModule fresh;
    if (!GameModule_Load(&fresh, path, scratch_dir())) {
        snprintf(status, sizeof status, "Could not load (see log)");
        return;
    }
    mod_time = seen_time = GetFileModTime(path);

    // The game's component types are copied into the engine first, so the old library
    // can go; the edited scene (and a running game's world) take the new descriptions.
    Game_ApplyTypes(fresh.api, ed.world);
    if (!mod_loaded) {
        mod = fresh;
        mod_loaded = true;
        Log_Info("Game library loaded: %s", mod.name);
    } else if (playing && fresh.api->state_size != state_size) {
        // The state's layout changed: the old state means nothing to the new code
        mod.api->stop(state, &host);
        session_end(false);
        GameModule_Unload(&mod);
        mod = fresh;
        Log_Info("Game reloaded; its state changed size, so play restarted");
        session_start();
    } else {
        if (playing) Game_ApplyTypes(fresh.api, host.world);
        GameModule_Unload(&mod);         // the new code is already loaded: swap
        mod = fresh;
        if (playing && mod.api->reloaded) mod.api->reloaded(state, &host);
        Log_Info("Game reloaded%s", playing ? " while playing" : "");
    }
    snprintf(status, sizeof status, "Loaded: %s", mod.name);
}

static void start_build(void) {
    if (!ed.has_project) return;
    if (Build_Start(setting("game_build", DEFAULT_BUILD), ed.project.root))
        snprintf(status, sizeof status, "Building...");
}

// ---------- Public ----------

void Play_ApplyGameTypes(World *w) {
    if (mod_loaded) Game_ApplyTypes(mod.api, w);
    else if (w) World_UpdateTypes(w);
}

void Play_ProjectOpened(void) {
    Play_ProjectClosed();
    source_sig = source_signature();
    load_module();
}

void Play_ProjectClosed(void) {
    session_end(true);
    if (mod_loaded) GameModule_Unload(&mod);
    mod_loaded = false;
    start_after_build = false;
    snprintf(status, sizeof status, "No game library loaded");
}

void Play_Shutdown(void) {
    Play_ProjectClosed();
    Build_Stop();
}

bool Play_IsPlaying(void) { return playing; }

void Play_Toggle(void) {
    if (playing) { session_end(true); return; }
    if (!mod_loaded) {
        Log_Info("The game is not built yet: building it, then Play starts");
        start_after_build = true;
        start_build();
        return;
    }
    session_start();
}

void Play_Frame(float dt, int view_w, int view_h) {
    if (!ed.has_project) return;

    // Builds
    Build_Poll();
    BuildState result;
    if (Build_TakeFinished(&result)) {
        if (result == BUILD_OK) {
            if (!mod_loaded || GetFileModTime(module_path()) != mod_time) load_module();
            else snprintf(status, sizeof status, "Loaded: %s (up to date)", mod.name);
            if (start_after_build && mod_loaded && !playing) session_start();
        } else {
            snprintf(status, sizeof status, "Build failed (see log)");
        }
        start_after_build = false;
    }

    // Watch the code and the library
    if (GetTime() >= next_scan && Build_Poll() != BUILD_RUNNING) {
        next_scan = GetTime() + 0.75;
        long sig = source_signature();
        if (sig != source_sig) {
            source_sig = sig;
            if (auto_rebuild) start_build();
        } else if (FileExists(module_path())) {
            long t = GetFileModTime(module_path());       // built outside the editor
            if (t != mod_time) {
                if (t == seen_time) load_module();        // unchanged since the last look: finished writing
                seen_time = t;
            }
        }
    }

    // The game
    if (playing) {
        host.width = view_w;
        host.height = view_h;
        mod.api->update(state, &host, dt);
        if (quit_asked) session_end(true);
    }
}

void Play_Draw(int view_w, int view_h) {
    if (!playing) return;
    host.width = view_w;
    host.height = view_h;
    mod.api->draw(state, &host);
}

void Play_Panel(Rectangle area, void *user) {
    (void)user;
    if (!ed.has_project) return;
    Column c = Col_Begin(area);
    Col_Heading(&c, "Game");
    Ed_TextIn(status, Col_Row(&c, ROW_H - 6), Ed_Color(TEXT_COLOR_NORMAL));

    Rectangle row = Col_Row(&c, ROW_H + 4);
    if (GuiButton(Col_Split(row, 2, 0, 6), playing ? "Stop (F5)" : "Play (F5)")) Play_Toggle();
    bool building = Build_Poll() == BUILD_RUNNING;
    if (building) GuiDisable();
    if (GuiButton(Col_Split(row, 2, 1, 6), building ? "Building..." : "Build now")) start_build();
    GuiEnable();
    Rectangle ar = Col_Row(&c, ROW_H - 6);
    GuiCheckBox((Rectangle){ ar.x, ar.y + 2, ar.height - 4, ar.height - 4 }, "Rebuild when code is saved", &auto_rebuild);

    Col_Heading(&c, "Library");
    Ed_TextIn(setting("game_module", DEFAULT_MODULE), Col_Row(&c, ROW_H - 6), Ed_Color(TEXT_COLOR_DISABLED));
    Col_Heading(&c, "Build command");
    Ed_TextIn(setting("game_build", DEFAULT_BUILD), Col_Row(&c, ROW_H - 6), Ed_Color(TEXT_COLOR_DISABLED));
    Col_Heading(&c, "Code folder");
    Ed_TextIn(setting("game_source", DEFAULT_SOURCE), Col_Row(&c, ROW_H - 6), Ed_Color(TEXT_COLOR_DISABLED));
    Ed_TextIn("Set these in project.json", Col_Row(&c, ROW_H - 8), Ed_Color(TEXT_COLOR_DISABLED));
}
