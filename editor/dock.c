#include "dock.h"
#include "raygui.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

#define MAX_PANELS   32
#define TAB_H        28
#define SPLIT        6        // grab width of a splitter
#define PAD          6
#define DRAG_START   6        // pixels the mouse moves before a tab press becomes a drag

typedef struct {
    char        id[32], title[48];
    DockRegion  region;
    bool        visible;
    DockDrawFn  fn;
    void       *user;
    Rectangle   tab, content;   // this frame's layout
    bool        laid_out;
} Panel;

static Panel panels[MAX_PANELS];
static int   count;
static int   active[DOCK_REGIONS] = { -1, -1, -1, -1 };
static float size[3] = { 320, 340, 190 };       // left width, right width, bottom height
static Rectangle region_rect[DOCK_REGIONS];
static bool  region_shown[DOCK_REGIONS];
static Rectangle area_rect;

static int   resizing = -1;                      // which splitter is being dragged (0..2)
static int   pressed_tab = -1;
static bool  dragging;
static Vector2 press_pos;

int Dock_Add(const char *id, const char *title, DockRegion region, DockDrawFn fn, void *user) {
    if (count >= MAX_PANELS) return -1;
    Panel *p = &panels[count];
    snprintf(p->id, sizeof p->id, "%s", id);
    snprintf(p->title, sizeof p->title, "%s", title);
    p->region = region < DOCK_REGIONS ? region : DOCK_CENTER;
    p->visible = true;
    p->fn = fn; p->user = user;
    if (active[p->region] < 0) active[p->region] = count;
    return count++;
}

int  Dock_Count(void) { return count; }
bool Dock_Visible(int i) { return i >= 0 && i < count && panels[i].visible; }
const char *Dock_Title(int i) { return i >= 0 && i < count ? panels[i].title : ""; }
bool Dock_Busy(void) { return resizing >= 0 || dragging; }

void Dock_SetVisible(int i, bool v) {
    if (i < 0 || i >= count) return;
    panels[i].visible = v;
    if (v && (active[panels[i].region] < 0 || !panels[active[panels[i].region]].visible)) active[panels[i].region] = i;
}

void Dock_Focus(int i) {
    if (i < 0 || i >= count) return;
    panels[i].visible = true;
    active[panels[i].region] = i;
}

bool Dock_ContentRect(int i, Rectangle *out) {
    if (i < 0 || i >= count || !panels[i].laid_out) return false;
    *out = panels[i].content;
    return true;
}

// The active tab of a region, or another visible one if that was hidden or moved away
static int region_active(DockRegion r) {
    int a = active[r];
    if (a >= 0 && panels[a].visible && panels[a].region == r) return a;
    for (int i = 0; i < count; i++)
        if (panels[i].visible && panels[i].region == r) { active[r] = i; return i; }
    active[r] = -1;
    return -1;
}

// Text left-aligned in r, centred up and down, in the gui's font and size
static void draw_text(const char *t, Rectangle r, Color c) {
    float sz = (float)GuiGetStyle(DEFAULT, TEXT_SIZE), sp = (float)GuiGetStyle(DEFAULT, TEXT_SPACING);
    DrawTextEx(GuiGetFont(), t, (Vector2){ r.x, r.y + (r.height - sz) * 0.5f }, sz, sp, c);
}

static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

static void layout(Rectangle a) {
    for (int r = 0; r < DOCK_REGIONS; r++) region_shown[r] = region_active((DockRegion)r) >= 0;
    float lw = region_shown[DOCK_LEFT]  ? clampf(size[0], 160, a.width * 0.4f) : 0;
    float rw = region_shown[DOCK_RIGHT] ? clampf(size[1], 160, a.width * 0.4f) : 0;
    float bh = region_shown[DOCK_BOTTOM] ? clampf(size[2], 90, a.height * 0.6f) : 0;
    region_rect[DOCK_LEFT]   = (Rectangle){ a.x, a.y, lw, a.height };
    region_rect[DOCK_RIGHT]  = (Rectangle){ a.x + a.width - rw, a.y, rw, a.height };
    region_rect[DOCK_BOTTOM] = (Rectangle){ a.x + lw, a.y + a.height - bh, a.width - lw - rw, bh };
    region_rect[DOCK_CENTER] = (Rectangle){ a.x + lw, a.y, a.width - lw - rw, a.height - bh };

    for (int i = 0; i < count; i++) panels[i].laid_out = false;
    for (int r = 0; r < DOCK_REGIONS; r++) {
        if (!region_shown[r]) continue;
        Rectangle rr = region_rect[r];
        float x = rr.x + 2;
        for (int i = 0; i < count; i++) {
            Panel *p = &panels[i];
            if (!p->visible || p->region != (DockRegion)r) continue;
            float w = (float)GuiGetTextWidth(p->title) + 24;
            p->tab = (Rectangle){ x, rr.y + 2, w, TAB_H - 2 };
            x += w + 2;
            p->content = (Rectangle){ rr.x + PAD, rr.y + TAB_H + PAD, rr.width - 2 * PAD, rr.height - TAB_H - 2 * PAD };
            if (p->content.width < 0) p->content.width = 0;
            if (p->content.height < 0) p->content.height = 0;
            p->laid_out = (i == active[r]);
        }
    }
}

static Rectangle splitter(int s) {
    switch (s) {
    case 0: return (Rectangle){ region_rect[DOCK_LEFT].x + region_rect[DOCK_LEFT].width - SPLIT / 2, area_rect.y, SPLIT, area_rect.height };
    case 1: return (Rectangle){ region_rect[DOCK_RIGHT].x - SPLIT / 2, area_rect.y, SPLIT, area_rect.height };
    default: return (Rectangle){ region_rect[DOCK_BOTTOM].x, region_rect[DOCK_BOTTOM].y - SPLIT / 2, region_rect[DOCK_BOTTOM].width, SPLIT };
    }
}

static bool splitter_shown(int s) {
    return region_shown[s == 0 ? DOCK_LEFT : s == 1 ? DOCK_RIGHT : DOCK_BOTTOM];
}

// Which region a dragged tab would land in: the outer fifth of each side, else the centre
static DockRegion drop_target(Vector2 m) {
    Rectangle a = area_rect;
    if (m.x < a.x + a.width * 0.2f) return DOCK_LEFT;
    if (m.x > a.x + a.width * 0.8f) return DOCK_RIGHT;
    if (m.y > a.y + a.height * 0.75f) return DOCK_BOTTOM;
    return DOCK_CENTER;
}

static Rectangle drop_rect(DockRegion r) {
    Rectangle a = area_rect;
    if (region_shown[r]) return region_rect[r];
    switch (r) {
    case DOCK_LEFT:   return (Rectangle){ a.x, a.y, a.width * 0.2f, a.height };
    case DOCK_RIGHT:  return (Rectangle){ a.x + a.width * 0.8f, a.y, a.width * 0.2f, a.height };
    case DOCK_BOTTOM: return (Rectangle){ a.x + a.width * 0.2f, a.y + a.height * 0.75f, a.width * 0.6f, a.height * 0.25f };
    default:          return region_rect[DOCK_CENTER];
    }
}

void Dock_Begin(Rectangle a) {
    area_rect = a;
    layout(a);
    Vector2 m = GetMousePosition();
    bool locked = GuiIsLocked();

    // Resizing
    if (resizing >= 0) {
        if (resizing == 0) size[0] = m.x - a.x;
        else if (resizing == 1) size[1] = a.x + a.width - m.x;
        else size[2] = a.y + a.height - m.y;
        if (!IsMouseButtonDown(MOUSE_BUTTON_LEFT)) resizing = -1;
        layout(a);
    } else if (!locked && pressed_tab < 0) {
        for (int s = 0; s < 3; s++) {
            if (!splitter_shown(s) || !CheckCollisionPointRec(m, splitter(s))) continue;
            SetMouseCursor(s == 2 ? MOUSE_CURSOR_RESIZE_NS : MOUSE_CURSOR_RESIZE_EW);
            if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) resizing = s;
            break;
        }
    }

    // Tabs: click to switch, drag to move to another region
    if (!locked && resizing < 0 && pressed_tab < 0 && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
        for (int r = 0; r < DOCK_REGIONS; r++) {
            if (!region_shown[r]) continue;
            for (int i = 0; i < count; i++) {
                if (!panels[i].visible || panels[i].region != (DockRegion)r) continue;
                if (CheckCollisionPointRec(m, panels[i].tab)) { pressed_tab = i; press_pos = m; active[r] = i; }
            }
        }
        if (pressed_tab >= 0) layout(a);
    }
    if (pressed_tab >= 0) {
        if (!dragging && (fabsf(m.x - press_pos.x) > DRAG_START || fabsf(m.y - press_pos.y) > DRAG_START)) dragging = true;
        if (!IsMouseButtonDown(MOUSE_BUTTON_LEFT)) {
            if (dragging) {
                DockRegion to = drop_target(m);
                panels[pressed_tab].region = to;
                active[to] = pressed_tab;
                layout(a);
            }
            pressed_tab = -1;
            dragging = false;
        }
    }
    if (resizing < 0 && !dragging) {
        bool over_split = false;
        for (int s = 0; s < 3; s++) if (splitter_shown(s) && CheckCollisionPointRec(m, splitter(s))) over_split = true;
        if (!over_split) SetMouseCursor(MOUSE_CURSOR_DEFAULT);
    }
}

void Dock_End(void) {
    Color bg     = GetColor((unsigned)GuiGetStyle(DEFAULT, BACKGROUND_COLOR));
    Color line   = GetColor((unsigned)GuiGetStyle(DEFAULT, LINE_COLOR));
    Color text   = GetColor((unsigned)GuiGetStyle(DEFAULT, TEXT_COLOR_NORMAL));
    Color accent = GetColor((unsigned)GuiGetStyle(DEFAULT, BORDER_COLOR_FOCUSED));
    Color tabbg  = GetColor((unsigned)GuiGetStyle(DEFAULT, BASE_COLOR_NORMAL));

    for (int r = 0; r < DOCK_REGIONS; r++) {
        if (!region_shown[r]) continue;
        Rectangle rr = region_rect[r];
        DrawRectangleRec(rr, bg);
        DrawRectangleRec((Rectangle){ rr.x, rr.y, rr.width, TAB_H }, tabbg);
        DrawRectangleLinesEx(rr, 1, line);
        BeginScissorMode((int)rr.x, (int)rr.y, (int)rr.width, TAB_H);
        for (int i = 0; i < count; i++) {
            Panel *p = &panels[i];
            if (!p->visible || p->region != (DockRegion)r) continue;
            bool on = (i == active[r]);
            DrawRectangleRec(p->tab, on ? bg : tabbg);
            if (on) DrawRectangle((int)p->tab.x, (int)p->tab.y, (int)p->tab.width, 2, accent);
            draw_text(p->title, (Rectangle){ p->tab.x + 12, p->tab.y, p->tab.width - 12, p->tab.height }, on ? text : Fade(text, 0.6f));
        }
        EndScissorMode();
        int a = active[r];
        if (a >= 0 && panels[a].fn) {
            Rectangle c = panels[a].content;
            BeginScissorMode((int)rr.x + 1, (int)(rr.y + TAB_H), (int)rr.width - 2, (int)(rr.height - TAB_H) - 1);
            panels[a].fn(c, panels[a].user);
            EndScissorMode();
        }
    }

    if (dragging && pressed_tab >= 0) {
        Vector2 m = GetMousePosition();
        DockRegion to = drop_target(m);
        Rectangle z = drop_rect(to);
        DrawRectangleRec(z, Fade(accent, 0.18f));
        DrawRectangleLinesEx(z, 2, accent);
        Rectangle ghost = { m.x + 8, m.y + 8, panels[pressed_tab].tab.width, TAB_H - 2 };
        DrawRectangleRec(ghost, bg);
        DrawRectangleLinesEx(ghost, 1, accent);
        draw_text(panels[pressed_tab].title, (Rectangle){ ghost.x + 12, ghost.y, ghost.width - 12, ghost.height }, text);
    }
}

// ---------- Saved layout ----------

void Dock_SaveLayout(Config *c) {
    Config_SetFloat(c, "dock.left", size[0]);
    Config_SetFloat(c, "dock.right", size[1]);
    Config_SetFloat(c, "dock.bottom", size[2]);
    char key[64];
    for (int i = 0; i < count; i++) {
        snprintf(key, sizeof key, "dock.%s.region", panels[i].id);
        Config_SetInt(c, key, panels[i].region);
        snprintf(key, sizeof key, "dock.%s.visible", panels[i].id);
        Config_SetBool(c, key, panels[i].visible);
        snprintf(key, sizeof key, "dock.%s.active", panels[i].id);
        Config_SetBool(c, key, active[panels[i].region] == i);
    }
}

void Dock_LoadLayout(const Config *c) {
    size[0] = Config_GetFloat(c, "dock.left", size[0], 160, 4000);
    size[1] = Config_GetFloat(c, "dock.right", size[1], 160, 4000);
    size[2] = Config_GetFloat(c, "dock.bottom", size[2], 90, 4000);
    char key[64];
    for (int i = 0; i < count; i++) {
        snprintf(key, sizeof key, "dock.%s.region", panels[i].id);
        panels[i].region = (DockRegion)Config_GetInt(c, key, panels[i].region, 0, DOCK_REGIONS - 1);
        snprintf(key, sizeof key, "dock.%s.visible", panels[i].id);
        panels[i].visible = Config_GetBool(c, key, panels[i].visible);
    }
    for (int i = 0; i < count; i++) {
        snprintf(key, sizeof key, "dock.%s.active", panels[i].id);
        if (Config_GetBool(c, key, false)) active[panels[i].region] = i;
    }
}
