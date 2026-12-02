// Last Breath Editor: opens a game project, edits its terrain, saves it.
//
//   lbeditor                 start screen (recent projects, open, new)
//   lbeditor <folder>        open that project straight away
//   --play                   start Play mode once the project is open
//   --screenshot <file.png>  save a picture of the window after a moment, then quit
//   --screenshot-at <frames> how long that moment is (default 90 frames)
#include "editor.h"
#include "dock.h"
#include "raygui.h"
#include "engine/app.h"
#include "engine/config.h"
#include "engine/log.h"
#include "engine/savefile.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

Editor ed;

#define MENU_H     28
#define STATUS_H   26
#define MAX_RECENT 8

static const char *start_folder;          // from the command line
static const char *shot_file;             // --screenshot
static int         shot_frame = 90;       // --screenshot-at
static bool        play_on_open;          // --play
static Config settings;
static char   settings_path[PROJECT_PATH_MAX + 16];
static int    panel_view, panel_scene, panel_inspect, panel_tools, panel_terrain, panel_project, panel_log, panel_game;

// ---------- Settings (recent projects, panel layout) ----------

static void settings_locate(void) {
    const char *base = getenv("XDG_CONFIG_HOME");
    char dir[PROJECT_PATH_MAX];
#ifdef _WIN32
    if (!base) base = getenv("APPDATA");
    snprintf(dir, sizeof dir, "%s/LastBreathEditor", base ? base : ".");
#else
    if (base && base[0]) snprintf(dir, sizeof dir, "%s/lastbreath", base);
    else snprintf(dir, sizeof dir, "%s/.config/lastbreath", getenv("HOME") ? getenv("HOME") : ".");
#endif
    SaveFile_MakeFolder(dir);
    snprintf(settings_path, sizeof settings_path, "%s/editor.cfg", dir);
}

static void recent_add(const char *folder) {
    char list[MAX_RECENT][CONFIG_VALUE_MAX];
    int n = 0;
    snprintf(list[n++], CONFIG_VALUE_MAX, "%s", folder);
    char key[16];
    for (int i = 0; i < MAX_RECENT && n < MAX_RECENT; i++) {
        snprintf(key, sizeof key, "recent%d", i);
        const char *v = Config_Get(&settings, key, "");
        if (v[0] && strcmp(v, folder) != 0) snprintf(list[n++], CONFIG_VALUE_MAX, "%s", v);
    }
    for (int i = 0; i < MAX_RECENT; i++) {
        snprintf(key, sizeof key, "recent%d", i);
        Config_Set(&settings, key, i < n ? list[i] : "");
    }
    Config_Save(&settings, settings_path, "Last Breath Editor settings");
}

// ---------- Project ----------

static void update_title(void) {
    static char last[256];
    char title[256];
    if (ed.has_project) snprintf(title, sizeof title, "%s%s - %s", ed.project.name, ed.dirty ? " *" : "", EDITOR_NAME);
    else snprintf(title, sizeof title, "%s", EDITOR_NAME);
    if (strcmp(title, last) != 0) { SetWindowTitle(title); snprintf(last, sizeof last, "%s", title); }
}

void Editor_ReplaceTerrain(Terrain *t) {
    TerrainTool_ResetStroke();
    History_Clear();
    Terrain_Free(ed.terrain);
    ed.terrain = t;
    if (t) Viewport_FocusOn(Terrain_Center(t));
}

static bool load_project_terrain(void) {
    Terrain *t = NULL;
    if (ed.project.main_terrain[0]) {
        const char *path = Project_Path(&ed.project, ed.project.main_terrain);
        if (FileExists(path)) {
            t = Terrain_Load(path);
            if (!t) { Log_Error("Could not read the terrain %s; nothing was changed", path); return false; }
            Log_Info("Loaded terrain %s (%d cells)", ed.project.main_terrain, Terrain_Cells(t));
        }
    }
    if (!t) {
        t = Terrain_Create(512, 1.0f);
        Log_Info("No terrain yet: started a flat 512 x 512 m one (saved with the project)");
        ed.dirty = true;
    }
    Editor_ReplaceTerrain(t);
    return true;
}

static void open_scene(void) {
    ed.models = ModelCache_Create(ed.project.root, true);
    SceneEdit_Open();
    ed.tool = TOOL_SELECT;
}

bool Editor_OpenProject(const char *folder) {
    Editor_CloseProject();
    if (!Project_Open(&ed.project, folder)) {
        Log_Error("No project at %s (it needs a project.json)", folder);
        return false;
    }
    ed.has_project = true;
    ed.dirty = false;
    if (!load_project_terrain()) { Editor_CloseProject(); return false; }
    Play_ProjectOpened();                 // the game library first: its types are in the scene
    open_scene();
    recent_add(ed.project.root);
    return true;
}

bool Editor_CreateProject(const char *folder, const char *name) {
    Editor_CloseProject();
    if (!Project_Create(&ed.project, folder, name)) return false;
    ed.has_project = true;
    ed.dirty = false;
    load_project_terrain();
    Play_ProjectOpened();
    open_scene();
    recent_add(ed.project.root);
    return true;
}

void Editor_CloseProject(void) {
    Play_ProjectClosed();
    Editor_ReplaceTerrain(NULL);
    SceneEdit_Close();
    if (ed.models) ModelCache_Destroy(ed.models);
    ed.models = NULL;
    if (ed.has_project) Project_Close(&ed.project);
    ed.has_project = false;
    ed.dirty = false;
}

bool Editor_Save(void) {
    if (!ed.has_project) return false;
    TerrainTool_ResetStroke();
    if (ed.terrain) {
        if (!ed.project.main_terrain[0]) snprintf(ed.project.main_terrain, sizeof ed.project.main_terrain, "%s", DEFAULT_TERRAIN_PATH);
        SaveFile_MakeFolder(Project_Path(&ed.project, "terrain"));
        if (!Terrain_Save(ed.terrain, Project_Path(&ed.project, ed.project.main_terrain))) return false;
    }
    if (!SceneEdit_Save()) return false;
    if (!Project_Save(&ed.project)) return false;
    ed.dirty = false;
    Log_Info("Saved %s", ed.project.name);
    return true;
}

// ---------- Dialogs ----------

typedef enum { PENDING_NONE, PENDING_QUIT, PENDING_CLOSE } Pending;
static Pending pending;            // what waits on the "unsaved changes" question

static void run_pending(void) {
    if (pending == PENDING_QUIT) App_RequestQuit();
    else if (pending == PENDING_CLOSE) Editor_CloseProject();
    pending = PENDING_NONE;
}

static void ask_or_run(Pending what) {
    pending = what;
    if (!ed.dirty) run_pending();
}

static bool modal_open(void) { return pending != PENDING_NONE; }

static void draw_modal(void) {
    if (!modal_open()) return;
    float W = 520, H = 170;
    DrawRectangle(0, 0, GetScreenWidth(), GetScreenHeight(), (Color){ 0, 0, 0, 120 });
    Rectangle r = { (GetScreenWidth() - W) / 2, (GetScreenHeight() - H) / 2, W, H };
    GuiPanel(r, NULL);
    Ed_Text("Save changes before closing?", r.x + 20, r.y + 20, Ed_Color(TEXT_COLOR_FOCUSED));
    Ed_Text("Unsaved changes will be lost otherwise.", r.x + 20, r.y + 56, Ed_Color(TEXT_COLOR_DISABLED));
    Rectangle row = { r.x + 20, r.y + H - 52, W - 40, 32 };
    if (GuiButton(Col_Split(row, 3, 0, 10), "Save")) { if (Editor_Save()) run_pending(); else pending = PENDING_NONE; }
    if (GuiButton(Col_Split(row, 3, 1, 10), "Don't save")) { ed.dirty = false; run_pending(); }
    if (GuiButton(Col_Split(row, 3, 2, 10), "Cancel") || IsKeyPressed(KEY_ESCAPE)) pending = PENDING_NONE;
}

// ---------- Menu bar ----------

typedef enum {
    ACT_NONE, ACT_SAVE, ACT_CLOSE, ACT_QUIT, ACT_UNDO, ACT_REDO, ACT_FRAME, ACT_RESET_LAYOUT, ACT_PLAY,
    ACT_PANEL_0 = 100           // + panel number: show or hide it
} Action;

typedef struct { const char *label, *keys; int action; } MenuItem;
typedef struct { const char *title; MenuItem items[12]; int count; Rectangle rect; } Menu;

static Menu menus[3];
static int  menu_count, open_menu = -1;

static void menus_build(void) {
    menus[0] = (Menu){ "File", { { "Save", "Ctrl+S", ACT_SAVE }, { "Close project", "", ACT_CLOSE }, { "Quit", "Ctrl+Q", ACT_QUIT } }, 3, { 0, 0, 0, 0 } };
    menus[1] = (Menu){ "Edit", { { "Undo", "Ctrl+Z", ACT_UNDO }, { "Redo", "Ctrl+Y", ACT_REDO }, { "Play / Stop", "F5", ACT_PLAY } }, 3, { 0, 0, 0, 0 } };
    Menu v = { 0 };
    v.title = "View";
    v.items[v.count++] = (MenuItem){ "Frame terrain", "F", ACT_FRAME };
    for (int i = 0; i < Dock_Count() && v.count < 11; i++)
        v.items[v.count++] = (MenuItem){ Dock_Title(i), "", ACT_PANEL_0 + i };
    menus[2] = v;
    menu_count = 3;
}

static void do_action(int a) {
    switch (a) {
    case ACT_SAVE:  Editor_Save(); break;
    case ACT_CLOSE: ask_or_run(PENDING_CLOSE); break;
    case ACT_QUIT:  ask_or_run(PENDING_QUIT); break;
    case ACT_UNDO:  if (!Play_IsPlaying()) { TerrainTool_ResetStroke(); History_Undo(); } break;
    case ACT_REDO:  if (!Play_IsPlaying()) { TerrainTool_ResetStroke(); History_Redo(); } break;
    case ACT_PLAY:  Play_Toggle(); break;
    case ACT_FRAME: if (ed.terrain) Viewport_FocusOn(Terrain_Center(ed.terrain)); break;
    default:
        if (a >= ACT_PANEL_0 && a < ACT_PANEL_0 + Dock_Count()) {
            int p = a - ACT_PANEL_0;
            if (Dock_Visible(p)) Dock_SetVisible(p, false); else Dock_Focus(p);
        }
    }
}

static float menu_item_w(const Menu *m) {
    float w = 200;
    for (int i = 0; i < m->count; i++) {
        float tw = (float)GuiGetTextWidth(m->items[i].label) + (float)GuiGetTextWidth(m->items[i].keys) + 60;
        if (tw > w) w = tw;
    }
    return w;
}

static Rectangle dropdown_rect(int m) {
    return (Rectangle){ menus[m].rect.x, MENU_H, menu_item_w(&menus[m]), menus[m].count * (float)ROW_H + 8 };
}

// Clicks on the menu bar and its open list (before the rest of the UI sees the mouse)
static void menu_input(void) {
    if (!ed.has_project) { open_menu = -1; return; }
    float x = 6;
    for (int i = 0; i < menu_count; i++) {
        menus[i].rect = (Rectangle){ x, 0, (float)GuiGetTextWidth(menus[i].title) + 24, MENU_H };
        x += menus[i].rect.width;
    }
    if (modal_open()) { open_menu = -1; return; }
    Vector2 m = GetMousePosition();
    for (int i = 0; i < menu_count; i++) {
        if (!CheckCollisionPointRec(m, menus[i].rect)) continue;
        if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) { open_menu = (open_menu == i) ? -1 : i; return; }
        if (open_menu >= 0) open_menu = i;              // slide across the bar while open
    }
    if (open_menu < 0) return;
    Rectangle d = dropdown_rect(open_menu);
    if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT) || IsKeyPressed(KEY_ESCAPE)) {
        if (CheckCollisionPointRec(m, d)) {
            int i = (int)((m.y - d.y - 4) / ROW_H);
            if (i >= 0 && i < menus[open_menu].count) do_action(menus[open_menu].items[i].action);
        }
        open_menu = -1;
    }
}

static void draw_menu_bar(void) {
    DrawRectangle(0, 0, GetScreenWidth(), MENU_H, Ed_Color(BASE_COLOR_NORMAL));
    DrawRectangle(0, MENU_H - 1, GetScreenWidth(), 1, Ed_Color(LINE_COLOR));
    if (!ed.has_project) return;
    Vector2 m = GetMousePosition();
    for (int i = 0; i < menu_count; i++) {
        Rectangle r = menus[i].rect;
        if (i == open_menu || (CheckCollisionPointRec(m, r) && !modal_open())) DrawRectangleRec(r, Ed_Color(BASE_COLOR_FOCUSED));
        Ed_TextIn(menus[i].title, (Rectangle){ r.x + 12, r.y, r.width, r.height }, Ed_Color(TEXT_COLOR_NORMAL));
    }
    if (open_menu < 0) return;
    Menu *mn = &menus[open_menu];
    Rectangle d = dropdown_rect(open_menu);
    DrawRectangleRec(d, Ed_Color(BASE_COLOR_NORMAL));
    DrawRectangleLinesEx(d, 1, Ed_Color(BORDER_COLOR_NORMAL));
    for (int i = 0; i < mn->count; i++) {
        Rectangle r = { d.x + 4, d.y + 4 + i * ROW_H, d.width - 8, ROW_H };
        if (CheckCollisionPointRec(m, r)) DrawRectangleRec(r, Ed_Color(BASE_COLOR_PRESSED));
        bool disabled = (mn->items[i].action == ACT_UNDO && !History_CanUndo()) ||
                        (mn->items[i].action == ACT_REDO && !History_CanRedo());
        char label[64];
        int a = mn->items[i].action;
        if (a >= ACT_PANEL_0) snprintf(label, sizeof label, "%s %s", Dock_Visible(a - ACT_PANEL_0) ? "[x]" : "[ ]", mn->items[i].label);
        else snprintf(label, sizeof label, "%s", mn->items[i].label);
        Ed_TextIn(label, (Rectangle){ r.x + 10, r.y, r.width, r.height }, disabled ? Ed_Color(TEXT_COLOR_DISABLED) : Ed_Color(TEXT_COLOR_NORMAL));
        float kw = (float)GuiGetTextWidth(mn->items[i].keys);
        Ed_TextIn(mn->items[i].keys, (Rectangle){ r.x + r.width - kw - 10, r.y, kw, r.height }, Ed_Color(TEXT_COLOR_DISABLED));
    }
}

// ---------- Shortcuts ----------

static void shortcuts(void) {
    if (modal_open() || Editor_TextEditing()) return;
    bool ctrl = IsKeyDown(KEY_LEFT_CONTROL) || IsKeyDown(KEY_RIGHT_CONTROL);
    bool shift = IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT);
    if (ctrl && IsKeyPressed(KEY_Q)) { do_action(ACT_QUIT); return; }
    if (!ed.has_project) return;
    if (IsKeyPressed(KEY_F5)) do_action(ACT_PLAY);
    if (ctrl && IsKeyPressed(KEY_S)) do_action(ACT_SAVE);
    if (ctrl && IsKeyPressed(KEY_Z)) do_action(shift ? ACT_REDO : ACT_UNDO);
    if (ctrl && IsKeyPressed(KEY_Y)) do_action(ACT_REDO);
    TerrainTool_HandleKeys();
    bool over_scene = Viewport_Hovered() || ScenePanel_Hovered();
    if (over_scene && !Play_IsPlaying() && ed.tool == TOOL_SELECT) {
        if (IsKeyPressed(KEY_DELETE)) SceneEdit_DeleteSelected();
        if (ctrl && IsKeyPressed(KEY_D)) SceneEdit_DuplicateSelected();
    }
}

// ---------- Start screen ----------

static char open_path[PROJECT_PATH_MAX], new_path[PROJECT_PATH_MAX], new_name[PROJECT_NAME_MAX] = "My Game";
static bool open_editing, new_path_editing, new_name_editing;

static void start_screen(void) {
    float W = 760, H = 500;
    Rectangle r = { (GetScreenWidth() - W) / 2, (GetScreenHeight() - H) / 2, W, H };
    GuiPanel(r, NULL);
    Column c = Col_Begin((Rectangle){ r.x + 24, r.y + 20, W - 48, H - 40 });
    Ed_TextIn(EDITOR_NAME, Col_Row(&c, 34), Ed_Color(BORDER_COLOR_FOCUSED));

    Col_Heading(&c, "Open a project folder");
    Rectangle row = Col_Row(&c, ROW_H + 4);
    bool go = Ed_TextBox((Rectangle){ row.x, row.y, row.width - 130, row.height }, open_path, sizeof open_path, &open_editing);
    if (GuiButton((Rectangle){ row.x + row.width - 120, row.y, 120, row.height }, "Open") || go) Editor_OpenProject(open_path);

    Col_Heading(&c, "Recent");
    int shown = 0;
    char key[16];
    for (int i = 0; i < MAX_RECENT; i++) {
        snprintf(key, sizeof key, "recent%d", i);
        const char *p = Config_Get(&settings, key, "");
        if (!p[0]) continue;
        char copy[CONFIG_VALUE_MAX];
        snprintf(copy, sizeof copy, "%s", p);              // opening rewrites the list
        if (GuiButton(Col_Row(&c, ROW_H), copy)) { Editor_OpenProject(copy); return; }
        if (++shown == 5) break;
    }
    if (!shown) Ed_TextIn("No recent projects", Col_Row(&c, ROW_H), Ed_Color(TEXT_COLOR_DISABLED));

    Col_Heading(&c, "New project");
    row = Col_Row(&c, ROW_H + 4);
    Ed_TextIn("Folder", (Rectangle){ row.x, row.y, 90, row.height }, Ed_Color(TEXT_COLOR_NORMAL));
    Ed_TextBox((Rectangle){ row.x + 90, row.y, row.width - 90, row.height }, new_path, sizeof new_path, &new_path_editing);
    row = Col_Row(&c, ROW_H + 4);
    Ed_TextIn("Name", (Rectangle){ row.x, row.y, 90, row.height }, Ed_Color(TEXT_COLOR_NORMAL));
    Ed_TextBox((Rectangle){ row.x + 90, row.y, row.width - 220, row.height }, new_name, sizeof new_name, &new_name_editing);
    if (GuiButton((Rectangle){ row.x + row.width - 120, row.y, 120, row.height }, "Create") && new_path[0])
        Editor_CreateProject(new_path, new_name);
}

// ---------- App ----------

static void on_init(World *w) {
    (void)w;
    Panels_Init();
    Ed_ApplyTheme();
    settings_locate();
    Config_Load(&settings, settings_path);

    Viewport_Init();
    TerrainTool_Init();
    panel_view    = Dock_Add("viewport", "Viewport", DOCK_CENTER, Viewport_Panel, NULL);
    panel_scene   = Dock_Add("scene", "Scene", DOCK_LEFT, ScenePanel_Panel, NULL);
    panel_tools   = Dock_Add("terrain_tools", "Terrain Tools", DOCK_LEFT, TerrainTool_ToolsPanel, NULL);
    panel_inspect = Dock_Add("inspector", "Inspector", DOCK_RIGHT, Inspector_Panel, NULL);
    panel_terrain = Dock_Add("terrain", "Terrain", DOCK_RIGHT, TerrainTool_TerrainPanel, NULL);
    panel_project = Dock_Add("project", "Project", DOCK_RIGHT, Panels_ProjectPanel, NULL);
    panel_log     = Dock_Add("log", "Log", DOCK_BOTTOM, Panels_LogPanel, NULL);
    panel_game    = Dock_Add("game", "Game", DOCK_RIGHT, Play_Panel, NULL);
    Dock_LoadLayout(&settings);
    menus_build();

    snprintf(open_path, sizeof open_path, "%s", Config_Get(&settings, "recent0", ""));
    if (start_folder && Editor_OpenProject(start_folder) && play_on_open) Play_Toggle();
    Log_Info("%s ready", EDITOR_NAME);
}

static void on_update(World *w, float dt) {
    (void)w;
    Ed_FrameStart();
    History_Frame();
    GuiUnlock();
    menu_input();
    shortcuts();
    bool game_has_mouse = Play_IsPlaying() && IsCursorHidden();
    if (open_menu >= 0 || modal_open() || game_has_mouse) GuiLock();
    if (ed.has_project) {
        Dock_Begin((Rectangle){ 0, MENU_H, (float)GetScreenWidth(), (float)(GetScreenHeight() - MENU_H - STATUS_H) });
        Viewport_Frame(ed.terrain);
        SceneEdit_Frame();
        if (ed.tool == TOOL_TERRAIN) TerrainTool_Frame(ed.terrain, dt);
        static float reload_timer;
        if ((reload_timer += dt) > 1.0f && ed.models) { reload_timer = 0; ModelCache_ReloadChanged(ed.models); }
        int vw, vh;
        Viewport_Size(&vw, &vh);
        Play_Frame(dt, vw, vh);
    }
    update_title();
    static int frames;
    if (shot_file && ++frames == shot_frame) { TakeScreenshot(shot_file); App_RequestQuit(); }
}

static void on_draw(World *w) {
    (void)w;
    if (ed.has_project) Viewport_Render(ed.terrain);
    ClearBackground(Ed_Color(BACKGROUND_COLOR));
    if (ed.has_project) {
        Dock_End();
        char status[200];
        snprintf(status, sizeof status, "%s%s    %s%s", Play_IsPlaying() ? "PLAYING    " : "", ed.dirty ? "Unsaved changes" : "All changes saved",
                 History_CanUndo() ? TextFormat("Ctrl+Z: undo %s", History_UndoLabel()) : "",
                 History_CanRedo() ? TextFormat("    Ctrl+Y: redo %s", History_RedoLabel()) : "");
        GuiStatusBar((Rectangle){ 0, (float)(GetScreenHeight() - STATUS_H), (float)GetScreenWidth(), STATUS_H }, status);
    } else {
        start_screen();
    }
    GuiUnlock();
    draw_menu_bar();
    draw_modal();
}

static bool on_close_requested(World *w) {
    (void)w;
    if (!ed.dirty) return true;
    pending = PENDING_QUIT;           // ask first; the dialog quits if they agree
    return false;
}

static void on_shutdown(World *w) {
    (void)w;
    Dock_SaveLayout(&settings);
    Config_Save(&settings, settings_path, "Last Breath Editor settings");
    Play_Shutdown();
    Editor_CloseProject();
    Viewport_Shutdown();
    Terrain_UnloadShared();
}

int main(int argc, char **argv) {
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--screenshot") == 0 && i + 1 < argc) shot_file = argv[++i];
        else if (strcmp(argv[i], "--screenshot-at") == 0 && i + 1 < argc) shot_frame = atoi(argv[++i]);
        else if (strcmp(argv[i], "--play") == 0) play_on_open = true;
        else start_folder = argv[i];
    }
    SetConfigFlags(FLAG_MSAA_4X_HINT);
    AppConfig cfg = {
        .title = EDITOR_NAME,
        .width = 1600, .height = 900, .target_fps = 120,
        .resizable = true, .min_width = 1024, .min_height = 640,
        .on_init = on_init, .on_update = on_update, .on_draw = on_draw,
        .on_shutdown = on_shutdown, .on_close_requested = on_close_requested,
    };
    return App_Run(&cfg);
}
