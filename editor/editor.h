#ifndef EDITOR_EDITOR_H
#define EDITOR_EDITOR_H
#include <stdbool.h>
#include <raylib.h>
#include "engine/project.h"
#include "engine/terrain.h"
#include "engine/scene.h"
#include "engine/scene_render.h"

// Last Breath Editor: shared state and the pieces each file provides.
//
//   main.c          window, start screen, menu bar, dialogs, shortcuts, settings
//   dock.c          docking panels
//   viewport.c      the 3D view: fly camera, render target, what is under the mouse
//   terrain_tool.c  sculpt and paint brushes, the Terrain and Terrain Tools panels
//   panels.c        the Project and Log panels
//   history.c       undo and redo (terrain strokes, value edits, structure changes)
//   selection.c     the selected entities
//   scene_edit.c    the edited scene (World) and changes to its structure
//   scene_panel.c   the Scene panel (the entity tree)
//   inspector.c     the Inspector (components, from reflection)
//   gizmo.c         move / rotate / scale handles in the viewport
//   play.c          Play mode, building the game, hot reload (game_module.c, build_runner.c)
//   widgets.c       small layout and drawing helpers over raygui

#define EDITOR_NAME          "Last Breath Editor"
#define DEFAULT_TERRAIN_PATH "terrain/main.terrain"
#define DEFAULT_SCENE_PATH   "scenes/main.scene"

typedef enum { TOOL_SELECT, TOOL_TERRAIN } EditorTool;

typedef struct {
    bool     has_project;
    Project  project;
    Terrain *terrain;
    World   *world;               // the edited scene (replaced by undo/redo of structure changes)
    SceneIds ids;                 // its core component ids
    ModelCache *models;           // the project's models, for drawing and picking
    EditorTool tool;              // what a left click in the viewport does
    bool     dirty;               // unsaved changes (terrain, scene or project settings)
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
Vector3 Viewport_PlacePoint(void);                // where a new entity goes: terrain ahead of the camera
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
void Play_ApplyGameTypes(World *w);                  // the game's component types into w

// ---------- history.c ----------
void History_Frame(void);                         // once per frame (tracks mouse presses)
void History_Push(TerrainUndo *u);                // takes ownership
// A component's bytes before and after a change (merged while one drag or typing lasts)
void History_Values(Entity e, ComponentId c, const void *before, const void *after, unsigned size);
void History_BeginWorld(void);                    // before a structure change ...
void History_EndWorld(const char *label);         // ... and after it: one undo step
void History_CancelWorld(void);                   // nothing changed after all
const char *History_UndoLabel(void);
const char *History_RedoLabel(void);
void History_Clear(void);
bool History_Undo(void);
bool History_Redo(void);
bool History_CanUndo(void);
bool History_CanRedo(void);

// ---------- selection.c ----------
int    Selection_Count(void);
Entity Selection_Get(int i);
Entity Selection_Primary(void);                   // the first selected (Inspector, gizmo)
bool   Selection_Has(Entity e);
void   Selection_Set(Entity e);                   // just this one (ENTITY_NULL: none)
void   Selection_Add(Entity e);
void   Selection_Remove(Entity e);
void   Selection_Toggle(Entity e);
void   Selection_Clear(void);
void   Selection_Validate(void);                  // drops entities that no longer exist
int    Selection_Roots(Entity *out, int max);     // selected, without ones under another selected

// ---------- scene_edit.c ----------
void   SceneEdit_Open(void);                      // the project's main scene (or an empty one)
void   SceneEdit_Close(void);
bool   SceneEdit_Save(void);
void   SceneEdit_Frame(void);                     // transforms, selection upkeep
Entity SceneEdit_Create(const char *name, Entity parent, Vector3 world_pos, const char *model);
void   SceneEdit_DeleteSelected(void);
void   SceneEdit_DuplicateSelected(void);
bool   SceneEdit_Reparent(Entity child, Entity parent, Entity before);
void   SceneEdit_AddComponent(Entity e, ComponentId c);
void   SceneEdit_RemoveComponent(Entity e, ComponentId c);
bool   SceneEdit_IsCore(ComponentId c);

// ---------- scene_panel.c / inspector.c ----------
void ScenePanel_Panel(Rectangle content, void *user);
bool ScenePanel_Hovered(void);
void ScenePanel_StartRename(Entity e);
void Inspector_Panel(Rectangle content, void *user);

// ---------- gizmo.c ----------
typedef enum { GIZMO_MOVE, GIZMO_ROTATE, GIZMO_SCALE } GizmoMode;
void Gizmo_SetMode(GizmoMode m);
GizmoMode Gizmo_Mode(void);
bool Gizmo_Frame(Camera3D cam, Ray mouse, bool hovered);   // true while it has the mouse
void Gizmo_Draw3D(Camera3D cam);
bool Gizmo_Busy(void);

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
void  Ed_FrameStart(void);
// Numbers: drag sideways to change (Shift finer, Ctrl coarser), click to type. True if changed.
bool  Ed_DragFloat(Rectangle r, float *v, float step, float min, float max, const char *fmt);
bool  Ed_DragInt(Rectangle r, int *v, int min, int max);                                            // once per frame, before any UI

#endif
