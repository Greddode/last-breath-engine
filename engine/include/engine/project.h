#ifndef ENGINE_PROJECT_H
#define ENGINE_PROJECT_H
#include <stdbool.h>

// A game project: a folder with a project.json at its top.
//
//     MyGame/
//       project.json     name, version, which terrain the game starts on
//       assets/          models, textures, sounds
//       scenes/          levels
//       terrain/         terrain files (engine/terrain.h)
//
// project.json is plain JSON, so it can be edited by hand and kept in git. Fields this
// version of the engine does not know are kept as they are when the project is saved.
//
// The editor creates and opens projects. A game finds its own with Project_Find, which looks
// in a folder and then in each folder above it: next to the executable for a shipped game,
// or a few folders up for a development build in build/.

#define PROJECT_PATH_MAX 512
#define PROJECT_NAME_MAX 64
#define PROJECT_FILE     "project.json"
#define PROJECT_FORMAT   1

typedef struct {
    char root[PROJECT_PATH_MAX];               // the folder, no trailing slash
    char name[PROJECT_NAME_MAX];
    char version[32];                          // the game's own version ("0.1.0")
    char main_terrain[PROJECT_PATH_MAX];       // relative to root ("terrain/main.terrain"); "" = none
    void *doc;                                 // the whole JSON file (private)
} Project;

// Make the folder (and its parents), the standard subfolders and a new project.json.
// Fails if the folder already has a project.json.
bool        Project_Create(Project *p, const char *folder, const char *name);
bool        Project_Open(Project *p, const char *folder);        // false if no readable project.json
bool        Project_Find(Project *p, const char *start_folder);  // start_folder, then its parents
bool        Project_Save(Project *p);                            // writes project.json
void        Project_Close(Project *p);

// Any other top-level text setting in project.json ("game_module", say). Get returns the
// fallback if it is missing or not text; Set adds or replaces it (written by Project_Save).
const char *Project_GetString(const Project *p, const char *key, const char *fallback);
void        Project_SetString(Project *p, const char *key, const char *value);

// root + "/" + relative. The answer lives in a small rotating buffer: copy it if you keep it.
const char *Project_Path(const Project *p, const char *relative);

#endif
