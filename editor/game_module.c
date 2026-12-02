#include "game_module.h"
#include "engine/log.h"
#include "engine/savefile.h"
#include <raylib.h>
#include <stdio.h>
#include <string.h>

#if defined(_WIN32)
    #define WIN32_LEAN_AND_MEAN
    #define NOGDI
    #define NOUSER
    #include <windows.h>
    #undef near
    #undef far
    static void *lib_open(const char *p)            { return (void *)LoadLibraryA(p); }
    static void *lib_sym(void *h, const char *s)    { return (void *)GetProcAddress((HMODULE)h, s); }
    static void  lib_close(void *h)                 { FreeLibrary((HMODULE)h); }
    static const char *lib_error(void)              { return "LoadLibrary failed"; }
    #define REMOVE_COPY_AFTER_LOAD 0                 // Windows keeps a loaded file locked
#else
    #include <dlfcn.h>
    static void *lib_open(const char *p)            { return dlopen(p, RTLD_NOW | RTLD_LOCAL); }
    static void *lib_sym(void *h, const char *s)    { return dlsym(h, s); }
    static void  lib_close(void *h)                 { dlclose(h); }
    static const char *lib_error(void)              { const char *e = dlerror(); return e ? e : "unknown"; }
    #define REMOVE_COPY_AFTER_LOAD 1                 // the loaded code stays mapped after removal
#endif

const char *GameModule_FileSuffix(void) {
#if defined(_WIN32)
    return ".dll";
#else
    return ".so";
#endif
}

bool GameModule_Load(GameModule *m, const char *path, const char *scratch_dir) {
    static int serial;
    memset(m, 0, sizeof *m);
    int size = 0;
    unsigned char *bytes = LoadFileData(path, &size);
    if (!bytes) return false;
    SaveFile_MakeFolder(scratch_dir);
    snprintf(m->live_path, sizeof m->live_path, "%s/game-live-%d%s", scratch_dir, ++serial, GameModule_FileSuffix());
    bool copied = SaveFileData(m->live_path, bytes, size);
    UnloadFileData(bytes);
    if (!copied) { Log_Error("Game: could not copy %s to %s", path, m->live_path); return false; }

    m->handle = lib_open(m->live_path);
    if (REMOVE_COPY_AFTER_LOAD) remove(m->live_path);
    if (!m->handle) { Log_Error("Game: could not load %s: %s", path, lib_error()); return false; }

    GameGetAPIFn get = (GameGetAPIFn)lib_sym(m->handle, GAME_GET_API_SYMBOL);
    m->api = get ? get() : NULL;
    if (!m->api) {
        Log_Error("Game: %s has no %s()", path, GAME_GET_API_SYMBOL);
        GameModule_Unload(m);
        return false;
    }
    if (m->api->api_version != GAME_API_VERSION) {
        Log_Error("Game: %s was built for game API %d, the editor speaks %d: rebuild it",
                  path, m->api->api_version, GAME_API_VERSION);
        GameModule_Unload(m);
        return false;
    }
    if (!m->api->start || !m->api->update || !m->api->draw || !m->api->stop || m->api->state_size == 0) {
        Log_Error("Game: %s is missing start/update/draw/stop or state_size", path);
        GameModule_Unload(m);
        return false;
    }
    snprintf(m->name, sizeof m->name, "%s", m->api->name ? m->api->name : "game");
    return true;
}

void GameModule_Unload(GameModule *m) {
    if (m->handle) lib_close(m->handle);
    if (!REMOVE_COPY_AFTER_LOAD && m->live_path[0]) remove(m->live_path);
    memset(m, 0, sizeof *m);
}
