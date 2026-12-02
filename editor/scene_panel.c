#include "editor.h"
#include "raygui.h"
#include <raymath.h>
#include <stdio.h>
#include <string.h>

// The Scene panel: the tree of entities.
//   click: select   Ctrl+click: add/remove   double-click or F2: rename
//   drag onto an entity: make it a child   onto the top edge of one: put it before
//   drag below the list: make it a root      right-click: menu   Delete, Ctrl+D
//   the arrow left of a name folds its children away

#define ROW  (ROW_H - 4)
#define INDENT 18
#define MAX_FOLDED 1024

static Entity folded[MAX_FOLDED];
static int    folded_count;
static float  scroll;
static Entity press_entity;           // pressed on this row
static Vector2 press_pos;
static bool   dragging;
static Entity rename_entity;
static char   rename_buf[64];
static bool   rename_editing;
static bool   menu_open;
static Vector2 menu_pos;
static Entity menu_entity;
static bool   panel_hovered;
static double last_click_time;
static Entity last_click_entity;

static bool is_folded(Entity e) {
    for (int i = 0; i < folded_count; i++) if (folded[i] == e) return true;
    return false;
}

static void toggle_fold(Entity e) {
    for (int i = 0; i < folded_count; i++)
        if (folded[i] == e) { folded[i] = folded[--folded_count]; return; }
    if (folded_count < MAX_FOLDED) folded[folded_count++] = e;
}

bool ScenePanel_Hovered(void) { return panel_hovered; }

void ScenePanel_StartRename(Entity e) {
    if (!ed.world || !World_IsAlive(ed.world, e)) return;
    rename_entity = e;
    rename_editing = true;
    snprintf(rename_buf, sizeof rename_buf, "%s", Scene_Name(ed.world, e));
}

static void finish_rename(void) {
    CName *n = World_GetRaw(ed.world, rename_entity, ed.ids.name);
    if (n && strcmp(n->text, rename_buf) != 0) {
        CName before = *n;
        snprintf(n->text, sizeof n->text, "%s", rename_buf);
        History_Values(rename_entity, ed.ids.name, &before, n, sizeof *n);
    }
    rename_entity = ENTITY_NULL;
    rename_editing = false;
}

// Where a drop at this row would go
typedef struct { Entity parent, before; } Drop;

typedef struct {
    Rectangle area;
    float y;
    Entity hover_row; Rectangle hover_rect;
} Walk;

static void draw_row(Walk *w, Entity e, int depth) {
    Rectangle r = { w->area.x, w->y, w->area.width, ROW };
    w->y += ROW;
    bool visible = r.y + r.height > w->area.y && r.y < w->area.y + w->area.height;
    Vector2 m = GetMousePosition();
    if (visible && CheckCollisionPointRec(m, r) && CheckCollisionPointRec(m, w->area)) { w->hover_row = e; w->hover_rect = r; }
    Entity child = Scene_FirstChild(ed.world, e);
    if (visible) {
        if (Selection_Has(e)) DrawRectangleRec(r, Selection_Primary() == e ? Ed_Color(BASE_COLOR_PRESSED) : Ed_Color(BASE_COLOR_FOCUSED));
        else if (w->hover_row == e) DrawRectangleRec(r, Fade(Ed_Color(BASE_COLOR_FOCUSED), 0.6f));
        float x = r.x + 4 + depth * INDENT;
        if (child) {
            Rectangle arrow = { x, r.y, INDENT, r.height };
            Ed_TextIn(is_folded(e) ? ">" : "v", arrow, Ed_Color(TEXT_COLOR_DISABLED));
            if (CheckCollisionPointRec(m, arrow) && IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && !GuiIsLocked()) {
                toggle_fold(e);
                press_entity = ENTITY_NULL;
            }
        }
        x += INDENT;
        Rectangle name_r = { x, r.y + 1, r.x + r.width - x - 2, r.height - 2 };
        if (rename_entity == e) {
            if (Ed_TextBox(name_r, rename_buf, sizeof rename_buf, &rename_editing) || !rename_editing) finish_rename();
            else if (IsKeyPressed(KEY_ESCAPE)) { rename_entity = ENTITY_NULL; rename_editing = false; }
        } else {
            const char *name = Scene_Name(ed.world, e);
            Ed_TextIn(name[0] ? name : "(no name)", name_r, name[0] ? Ed_Color(TEXT_COLOR_NORMAL) : Ed_Color(TEXT_COLOR_DISABLED));
        }
    }
    if (is_folded(e)) return;
    for (; child; child = Scene_NextSibling(ed.world, child)) draw_row(w, child, depth + 1);
}

static Drop drop_at(Entity row, Rectangle r, Vector2 m) {
    if (!row) return (Drop){ ENTITY_NULL, ENTITY_NULL };              // below the list: a root
    if (m.y < r.y + r.height * 0.3f) return (Drop){ Scene_Parent(ed.world, row), row };
    return (Drop){ row, ENTITY_NULL };
}

static bool menu_item(Rectangle *r, const char *label) {
    Rectangle row = *r;
    r->y += ROW_H;
    bool over = CheckCollisionPointRec(GetMousePosition(), row);
    if (over) DrawRectangleRec(row, Ed_Color(BASE_COLOR_PRESSED));
    Ed_TextIn(label, (Rectangle){ row.x + 10, row.y, row.width - 10, row.height }, Ed_Color(TEXT_COLOR_NORMAL));
    return over && IsMouseButtonReleased(MOUSE_BUTTON_LEFT);
}

static void draw_menu(Rectangle area) {
    const char *items[5];
    int n = 0;
    if (menu_entity) { items[n++] = "Create child"; items[n++] = "Duplicate (Ctrl+D)"; items[n++] = "Rename (F2)"; items[n++] = "Delete (Del)"; }
    else items[n++] = "Create entity";
    Rectangle r = { menu_pos.x, menu_pos.y, 220, (float)(n * ROW_H + 8) };
    if (r.x + r.width > area.x + area.width) r.x = area.x + area.width - r.width;
    if (r.y + r.height > area.y + area.height) r.y = area.y + area.height - r.height;
    DrawRectangleRec(r, Ed_Color(BASE_COLOR_NORMAL));
    DrawRectangleLinesEx(r, 1, Ed_Color(BORDER_COLOR_FOCUSED));
    Rectangle row = { r.x + 4, r.y + 4, r.width - 8, ROW_H };
    int chosen = -1;
    for (int i = 0; i < n; i++) if (menu_item(&row, items[i])) chosen = i;
    bool outside = !CheckCollisionPointRec(GetMousePosition(), r);
    if (chosen < 0) {
        if ((IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && outside) || IsKeyPressed(KEY_ESCAPE)) menu_open = false;
        return;
    }
    menu_open = false;
    Vector3 at = menu_entity ? Scene_WorldPosition(ed.world, menu_entity) : Viewport_PlacePoint();
    if (!menu_entity) SceneEdit_Create("Entity", ENTITY_NULL, at, NULL);
    else if (chosen == 0) SceneEdit_Create("Entity", menu_entity, at, NULL);
    else if (chosen == 1) SceneEdit_DuplicateSelected();
    else if (chosen == 2) ScenePanel_StartRename(menu_entity);
    else if (chosen == 3) SceneEdit_DeleteSelected();
}

void ScenePanel_Panel(Rectangle area, void *user) {
    (void)user;
    panel_hovered = false;
    if (!ed.world) return;
    Vector2 m = GetMousePosition();
    bool inside = CheckCollisionPointRec(m, area) && !GuiIsLocked();
    panel_hovered = inside;

    // Toolbar
    Rectangle bar = { area.x, area.y, area.width, ROW_H };
    if (GuiButton(Col_Split(bar, 2, 0, 6), "+ Entity")) SceneEdit_Create("Entity", ENTITY_NULL, Viewport_PlacePoint(), NULL);
    char count_text[48];
    snprintf(count_text, sizeof count_text, "%d entities", World_EntityCount(ed.world));
    Ed_TextIn(count_text, Col_Split(bar, 2, 1, 6), Ed_Color(TEXT_COLOR_DISABLED));
    Rectangle list = { area.x, area.y + ROW_H + 6, area.width, area.height - ROW_H - 6 };

    // Scrolling (the total height is known after drawing; clamp next frame)
    static float content_h;
    if (inside && !menu_open) scroll -= GetMouseWheelMove() * ROW * 3;
    float max_scroll = content_h - list.height;
    if (scroll > max_scroll) scroll = max_scroll;
    if (scroll < 0) scroll = 0;

    BeginScissorMode((int)list.x, (int)list.y, (int)list.width, (int)list.height);
    Walk w = { list, list.y - scroll, ENTITY_NULL, { 0, 0, 0, 0 } };
    bool locked = menu_open;
    if (locked) GuiLock();
    for (Entity e = Scene_FirstRoot(ed.world); e; e = Scene_NextSibling(ed.world, e)) draw_row(&w, e, 0);
    if (locked) GuiUnlock();
    content_h = w.y - (list.y - scroll);
    if (!World_EntityCount(ed.world))
        Ed_TextIn("Empty. Right-click or + Entity to add one.", (Rectangle){ list.x + 4, list.y, list.width, ROW }, Ed_Color(TEXT_COLOR_DISABLED));

    // Selecting, dragging, menus
    bool in_list = CheckCollisionPointRec(m, list) && !GuiIsLocked() && !menu_open;
    Entity row = w.hover_row;
    if (in_list && IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && rename_entity == ENTITY_NULL) {
        press_entity = row;
        press_pos = m;
        dragging = false;
        bool ctrl = IsKeyDown(KEY_LEFT_CONTROL) || IsKeyDown(KEY_RIGHT_CONTROL);
        if (row) {
            bool dbl = row == last_click_entity && GetTime() - last_click_time < 0.35;
            last_click_entity = row; last_click_time = GetTime();
            if (ctrl) Selection_Toggle(row);
            else if (!Selection_Has(row)) Selection_Set(row);
            if (dbl) ScenePanel_StartRename(row);
        } else if (!ctrl) {
            Selection_Clear();
        }
    }
    if (press_entity && IsMouseButtonDown(MOUSE_BUTTON_LEFT) && Vector2Distance(m, press_pos) > 6) dragging = true;
    if (dragging) {
        Drop d = drop_at(row, w.hover_rect, m);
        if (row) {
            Rectangle hr = w.hover_rect;
            if (d.before) DrawRectangle((int)hr.x, (int)hr.y - 1, (int)hr.width, 3, Ed_Color(BORDER_COLOR_FOCUSED));
            else DrawRectangleLinesEx(hr, 2, Ed_Color(BORDER_COLOR_FOCUSED));
        } else if (in_list) {
            DrawRectangle((int)list.x, (int)(list.y - scroll + content_h), (int)list.width, 3, Ed_Color(BORDER_COLOR_FOCUSED));
        }
        if (IsMouseButtonReleased(MOUSE_BUTTON_LEFT)) {
            if (in_list) {
                Entity roots[256];
                int n = Selection_Roots(roots, 256);
                bool ok = true;
                for (int i = 0; i < n; i++) if (roots[i] == d.parent || (d.parent && Scene_IsAncestor(ed.world, roots[i], d.parent))) ok = false;
                if (ok && n) {
                    History_BeginWorld();
                    for (int i = 0; i < n; i++) if (roots[i] != d.before) Scene_SetParent(ed.world, roots[i], d.parent, d.before, true);
                    History_EndWorld("Reparent");
                }
            }
            dragging = false;
        }
    }
    if (!IsMouseButtonDown(MOUSE_BUTTON_LEFT)) { press_entity = ENTITY_NULL; if (!IsMouseButtonReleased(MOUSE_BUTTON_LEFT)) dragging = false; }
    if (in_list && IsMouseButtonPressed(MOUSE_BUTTON_RIGHT)) {
        menu_open = true;
        menu_pos = m;
        menu_entity = row;
        if (row && !Selection_Has(row)) Selection_Set(row);
    }
    EndScissorMode();
    if (menu_open) draw_menu(area);

    // Keys while the mouse is over the panel
    if (inside && !Editor_TextEditing() && Selection_Primary() && IsKeyPressed(KEY_F2)) ScenePanel_StartRename(Selection_Primary());
}
