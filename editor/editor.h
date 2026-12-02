#ifndef EDITOR_EDITOR_H
#define EDITOR_EDITOR_H
#include <stdbool.h>
#include <raylib.h>
#include "engine/project.h"
#include "engine/terrain.h"

// Last Breath Editor: shared state and the pieces each file provides.
//
//   main.c          window, start screen, menu bar, dialogs, shortcuts, settings
//   dock.c          docking panels
//   viewport.c      the 3D view: fly camera, render target, what is under the mouse
//   terrain_tool.c  sculpt and paint brushes, the Terrain and Terrain Tools panels
//   panels.c        the Project and Log panels
//   history.c       undo and redo
//   play.c          Play mode, building the game, hot reload (game_module.c, build_runner.c)
//   widgets.c       small layout and drawing helpers over raygui

#define EDITOR_NAME          "Last Breath Editor"
#define DEFAULT_TERRAIN_PATH "terrain/main.terrain"

typedef struct {
    bool     has_project;
    Project  project;
    Terrain *terrain;
    bool     dirty;               // unsaved changes (terrain or project settings)
} Editor;

extern Editor ed;

// ---------- main.c ----------
bool Editor_OpenProject(const char *folder);
bool Editor_CreateProject(const char *folder, const char *name);
void Editor_CloseProject(void);
bool Editor_Save(void);
void Editor_ReplaceTerrain(Terrain *t);           // takes ownership; clears undo
bool Editor_TextEditing(void);                    // a text box has the keyboard

// ---------- viewport.c ----------
void Viewport_Init(void);
void Viewport_Shutdown(void);
void Viewport_Frame(Terrain *t);                  // camera move + pick (before drawing UI)
void Viewport_Panel(Rectangle content, void *user);   // dock panel callback
void Viewport_Render(Terrain *t);                 // the 3D scene into the view's texture
void Viewport_FocusOn(Vector3 target);
bool Viewport_Hovered(void);                      // the mouse is over the 3D view, nothing in front
bool Viewport_Flying(void);                       // right mouse held: keys move the camera
Ray  Viewport_MouseRay(void);
Vector3 Viewport_Eye(void);
void Viewport_Size(int *w, int *h);

// ---------- terrain_tool.c ----------
void TerrainTool_Init(void);
void TerrainTool_Frame(Terrain *t, float dt);     // brushing in the viewport
void TerrainTool_Draw3D(Terrain *t);              // brush ring, inside BeginMode3D
void TerrainTool_ToolsPanel(Rectangle content, void *user);
void TerrainTool_TerrainPanel(Rectangle content, void *user);
bool TerrainTool_HandleKeys(void);
void TerrainTool_ResetStroke(void);

// ---------- panels.c ----------
void Panels_Init(void);
void Panels_ProjectPanel(Rectangle content, void *user);
void Panels_LogPanel(Rectangle content, void *user);

// ---------- play.c ----------
void Play_ProjectOpened(void);
void Play_ProjectClosed(void);
void Play_Shutdown(void);
bool Play_IsPlaying(void);
void Play_Toggle(void);
void Play_Frame(float dt, int view_w, int view_h);   // builds, file watching, the game's update
void Play_Draw(int view_w, int view_h);              // the game's frame (into the viewport)
void Play_Panel(Rectangle content, void *user);

// ---------- history.c ----------
void History_Push(TerrainUndo *u);                // takes ownership
void History_Clear(void);
bool History_Undo(void);
bool History_Redo(void);
bool History_CanUndo(void);
bool History_CanRedo(void);

// ---------- widgets.c ----------
// A column layout: each call hands out the next row of the panel.
typedef struct { Rectangle area; float y; } Column;
Column    Col_Begin(Rectangle area);
Rectangle Col_Row(Column *c, float height);
Rectangle Col_Split(Rectangle row, int parts, int index, float gap);   // one part of a row
void      Col_Gap(Column *c, float height);
void      Col_Heading(Column *c, const char *text);

#define ROW_H 28

void  Ed_Text(const char *text, float x, float y, Color c);
void  Ed_TextIn(const char *text, Rectangle r, Color c);              // left, centred vertically
float Ed_TextSize(void);
Color Ed_Color(int property);                                         // a DEFAULT raygui style colour
void  Ed_ApplyTheme(void);
// A one-line text box that handles its own edit mode. True on Enter.
bool  Ed_TextBox(Rectangle r, char *text, int cap, bool *editing);
void  Ed_FrameStart(void);                                            // once per frame, before any UI

#endif
