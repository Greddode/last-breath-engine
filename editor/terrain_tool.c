#include "editor.h"
#include "raygui.h"
#include "engine/log.h"
#include <raymath.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

// Sculpting and painting. Left mouse in the view applies the brush; each press-to-release
// is one undo step. Shift swaps Raise and Lower. Ctrl+click picks the Flatten height.

static int   op = TERRAIN_BRUSH_RAISE;
static float radius = 12.0f, strength = 6.0f, falloff = 0.6f, flatten_h = 0.0f;
static int   layer = 1;
static bool  wire;

static bool    stroking, has_hit;
static Vector3 hit;

// New terrain and import settings
static int   size_choice = 2;               // index into sizes[]
static const int sizes[] = { 128, 256, 512, 1024, 2048 };
static bool  size_editing;
static float new_spacing = 1.0f;
static double confirm_until;                // "click again" window for Create
static char  import_path[256] = "assets/heightmap.png";
static bool  import_editing;
static float import_min = 0.0f, import_max = 120.0f;

void TerrainTool_Init(void) {}

void TerrainTool_ResetStroke(void) {
    if (stroking && ed.terrain) History_Push(Terrain_EndEdit(ed.terrain));
    stroking = false;
}

static TerrainBrush brush(void) {
    TerrainBrush b = { (TerrainBrushOp)op, { hit.x, hit.z }, radius, strength, falloff, flatten_h, layer };
    bool shift = IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT);
    if (shift && b.op == TERRAIN_BRUSH_RAISE) b.op = TERRAIN_BRUSH_LOWER;
    else if (shift && b.op == TERRAIN_BRUSH_LOWER) b.op = TERRAIN_BRUSH_RAISE;
    return b;
}

bool TerrainTool_HandleKeys(void) {
    if (Editor_TextEditing() || Viewport_Flying() || Play_IsPlaying()) return false;
    bool ctrl = IsKeyDown(KEY_LEFT_CONTROL) || IsKeyDown(KEY_RIGHT_CONTROL);
    if (ctrl) return false;
    if (ed.tool == TOOL_TERRAIN && IsKeyPressed(KEY_ESCAPE)) { TerrainTool_ResetStroke(); ed.tool = TOOL_SELECT; return true; }
    if (IsKeyPressed(KEY_LEFT_BRACKET))  { radius = fmaxf(1.0f, radius / 1.2f); return true; }
    if (IsKeyPressed(KEY_RIGHT_BRACKET)) { radius = fminf(200.0f, radius * 1.2f); return true; }
    for (int i = 0; i < TERRAIN_BRUSH_COUNT; i++)
        if (IsKeyPressed(KEY_ONE + i)) { op = i; ed.tool = TOOL_TERRAIN; return true; }
    return false;
}

void TerrainTool_Frame(Terrain *t, float dt) {
    has_hit = false;
    if (!t || Play_IsPlaying()) return;
    if (Viewport_Hovered() && !Viewport_Flying())
        has_hit = Terrain_Raycast(t, Viewport_MouseRay(), 8000.0f, &hit);

    bool ctrl = IsKeyDown(KEY_LEFT_CONTROL) || IsKeyDown(KEY_RIGHT_CONTROL);
    if (has_hit && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
        if (ctrl) {
            flatten_h = hit.y;
        } else {
            Terrain_BeginEdit(t);
            stroking = true;
        }
    }
    if (stroking) {
        if (has_hit && IsMouseButtonDown(MOUSE_BUTTON_LEFT)) {
            TerrainBrush b = brush();
            Terrain_ApplyBrush(t, &b, dt);
        }
        if (!IsMouseButtonDown(MOUSE_BUTTON_LEFT)) {
            TerrainUndo *u = Terrain_EndEdit(t);
            if (u) { History_Push(u); ed.dirty = true; }
            stroking = false;
        }
    }
    Terrain_SetWireframe(wire);
}

static void ring(Terrain *t, float r, Color c) {
    const int N = 72;
    Vector3 prev = { 0 };
    for (int i = 0; i <= N; i++) {
        float a = (float)i / N * 2.0f * PI;
        float x = hit.x + cosf(a) * r, z = hit.z + sinf(a) * r;
        Vector3 p = { x, Terrain_HeightAt(t, x, z) + 0.2f, z };
        if (i > 0) DrawLine3D(prev, p, c);
        prev = p;
    }
}

void TerrainTool_Draw3D(Terrain *t) {
    if (!has_hit) return;
    Color c = op == TERRAIN_BRUSH_PAINT ? Terrain_LayerTint(t, layer) : (Color){ 255, 220, 80, 255 };
    c = ColorBrightness(c, 0.3f);
    ring(t, radius, c);
    if (falloff < 0.98f) ring(t, radius * (1.0f - falloff), Fade(c, 0.6f));
    DrawLine3D(hit, Vector3Add(hit, Vector3Scale(Terrain_NormalAt(t, hit.x, hit.z), 2.0f)), c);
}

// ---------- Panels ----------

static void slider(Column *c, const char *label, float *v, float lo, float hi, const char *fmt) {
    Rectangle row = Col_Row(c, ROW_H);
    float lw = 110;
    Ed_TextIn(label, (Rectangle){ row.x, row.y, lw, row.height }, Ed_Color(TEXT_COLOR_NORMAL));
    Rectangle s = { row.x + lw, row.y, row.width - lw, row.height };
    GuiSliderBar(s, NULL, NULL, v, lo, hi);
    char text[32];
    snprintf(text, sizeof text, fmt, *v);
    float w = MeasureTextEx(GuiGetFont(), text, Ed_TextSize(), 2).x;
    Ed_Text(text, s.x + s.width - w - 8, s.y + (s.height - Ed_TextSize()) * 0.5f, Ed_Color(TEXT_COLOR_NORMAL));
}

static void hint(Column *c, const char *text) {
    Ed_TextIn(text, Col_Row(c, ROW_H - 8), Ed_Color(TEXT_COLOR_DISABLED));
}

static void layer_picker(Column *c, Terrain *t) {
    static const char *names[TERRAIN_LAYERS] = { "Grass", "Dirt", "Rock", "Sand" };
    Rectangle row = Col_Row(c, ROW_H + 8);
    for (int i = 0; i < TERRAIN_LAYERS; i++) {
        Rectangle r = Col_Split(row, TERRAIN_LAYERS, i, 6);
        bool over = CheckCollisionPointRec(GetMousePosition(), r) && !GuiIsLocked();
        if (over && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) layer = i;
        DrawRectangleRec(r, Terrain_LayerTint(t, i));
        DrawRectangleLinesEx(r, i == layer ? 3 : 1, i == layer ? Ed_Color(BORDER_COLOR_FOCUSED) : Ed_Color(BORDER_COLOR_NORMAL));
        float w = MeasureTextEx(GuiGetFont(), names[i], Ed_TextSize(), 2).x;
        Ed_Text(names[i], r.x + (r.width - w) / 2 + 1, r.y + (r.height - Ed_TextSize()) / 2 + 1, (Color){ 0, 0, 0, 160 });
        Ed_Text(names[i], r.x + (r.width - w) / 2, r.y + (r.height - Ed_TextSize()) / 2, WHITE);
    }
}

void TerrainTool_ToolsPanel(Rectangle area, void *user) {
    (void)user;
    Terrain *t = ed.terrain;
    if (!t) return;
    Column c = Col_Begin(area);
    Col_Heading(&c, "Brush");
    Rectangle grid = Col_Row(&c, ROW_H * 2 + 4);
    GuiSetStyle(TOGGLE, GROUP_PADDING, 4);
    float bw = (grid.width - 8) / 3;
    GuiToggleGroup((Rectangle){ grid.x, grid.y, bw, ROW_H }, "Raise;Lower;Smooth\nFlatten;Noise;Paint", &op);

    Col_Gap(&c, 4);
    slider(&c, "Radius", &radius, 1, 200, "%.1f m");
    slider(&c, "Strength", &strength, 0.1f, 30, "%.1f");
    slider(&c, "Falloff", &falloff, 0, 1, "%.2f");
    if (op == TERRAIN_BRUSH_FLATTEN) {
        slider(&c, "Height", &flatten_h, -200, 800, "%.1f m");
        hint(&c, "Ctrl+click: pick height");
    }
    if (op == TERRAIN_BRUSH_PAINT) {
        Col_Heading(&c, "Paint layer");
        layer_picker(&c, t);
    }
    Col_Heading(&c, "View");
    Rectangle wr = Col_Row(&c, ROW_H - 6);
    GuiCheckBox((Rectangle){ wr.x, wr.y + 2, wr.height - 4, wr.height - 4 }, "Wireframe", &wire);

    Col_Heading(&c, "Keys");
    hint(&c, "Left mouse: brush");
    hint(&c, "Shift: swap raise/lower");
    hint(&c, "1-6: tool  [ ]: size");
    hint(&c, "Ctrl+Z/Y: undo/redo");
}

static void create_terrain(void) {
    Terrain *t = Terrain_Create(sizes[size_choice], new_spacing);
    if (!t) { Log_Error("Could not create the terrain"); return; }
    Editor_ReplaceTerrain(t);
    ed.dirty = true;
}

static void import_heights(void) {
    const char *path = import_path[0] == '/' ? import_path : Project_Path(&ed.project, import_path);
    Image img = LoadImage(path);
    if (!img.data) { Log_Error("Heightmap not found: %s", path); return; }
    Terrain_BeginEdit(ed.terrain);
    Terrain_ImportHeights(ed.terrain, img, import_min, import_max);
    TerrainUndo *u = Terrain_EndEdit(ed.terrain);
    if (u) { History_Push(u); ed.dirty = true; }
    UnloadImage(img);
    Log_Info("Imported heights from %s (%.0f to %.0f m)", path, import_min, import_max);
}

void TerrainTool_TerrainPanel(Rectangle area, void *user) {
    (void)user;
    Terrain *t = ed.terrain;
    if (!t) return;
    Column c = Col_Begin(area);
    char text[160];

    Col_Heading(&c, "This terrain");
    snprintf(text, sizeof text, "%d x %d cells, %.2g m apart", Terrain_Cells(t), Terrain_Cells(t), Terrain_Spacing(t));
    Ed_TextIn(text, Col_Row(&c, ROW_H - 6), Ed_Color(TEXT_COLOR_NORMAL));
    snprintf(text, sizeof text, "%.0f x %.0f m", Terrain_Size(t), Terrain_Size(t));
    Ed_TextIn(text, Col_Row(&c, ROW_H - 6), Ed_Color(TEXT_COLOR_DISABLED));

    Col_Heading(&c, "Layer look");
    layer_picker(&c, t);
    Color tint = Terrain_LayerTint(t, layer);
    Rectangle pick = Col_Row(&c, 120);
    pick.width -= 30;                                   // room for the hue bar
    Color before = tint;
    GuiColorPicker(pick, NULL, &tint);
    if (memcmp(&before, &tint, sizeof tint) != 0) { Terrain_SetLayerTint(t, layer, tint); ed.dirty = true; }
    float tiling = 1.0f / Terrain_LayerTiling(t, layer);
    float was = tiling;
    slider(&c, "Repeat", &tiling, 0.5f, 32, "every %.1f m");
    if (tiling != was) { Terrain_SetLayer(t, layer, (Texture2D){ 0 }, tint, 1.0f / tiling); ed.dirty = true; }

    Col_Heading(&c, "Import heightmap");
    Rectangle row = Col_Row(&c, ROW_H);
    Ed_TextBox(row, import_path, sizeof import_path, &import_editing);
    slider(&c, "Lowest", &import_min, -200, 200, "%.0f m");
    slider(&c, "Highest", &import_max, 0, 1000, "%.0f m");
    if (GuiButton(Col_Row(&c, ROW_H), "Import (can be undone)")) import_heights();
    hint(&c, "Gray PNG, from project folder");

    Col_Heading(&c, "New terrain");
    Rectangle size_row = Col_Row(&c, ROW_H);
    slider(&c, "Spacing", &new_spacing, 0.25f, 4, "%.2f m");
    snprintf(text, sizeof text, "%.0f x %.0f m", sizes[size_choice] * new_spacing, sizes[size_choice] * new_spacing);
    Ed_TextIn(text, Col_Row(&c, ROW_H - 6), Ed_Color(TEXT_COLOR_DISABLED));
    bool armed = GetTime() < confirm_until;
    if (GuiButton(Col_Row(&c, ROW_H), armed ? "Click again: replaces this terrain" : "Create new terrain")) {
        if (armed) { create_terrain(); confirm_until = 0; }
        else confirm_until = GetTime() + 3.0;
    }

    // The dropdown last, so its open list draws over the controls below it
    Ed_TextIn("Cells", (Rectangle){ size_row.x, size_row.y, 110, size_row.height }, Ed_Color(TEXT_COLOR_NORMAL));
    if (GuiDropdownBox((Rectangle){ size_row.x + 110, size_row.y, size_row.width - 110, size_row.height },
                       "128;256;512;1024;2048", &size_choice, size_editing))
        size_editing = !size_editing;
}
