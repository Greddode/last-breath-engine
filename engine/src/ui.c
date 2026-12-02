#include "engine/ui.h"
#include <stdio.h>
#include <string.h>
#include <math.h>

#define DESIGN_HEIGHT   450.0f   // layouts are written for this window height
#define DRAG_THRESHOLD  4.0f     // pixels the mouse must move before a press becomes a drag
#define BUTTONS         3        // left, right, middle

static const Color PANEL_FILL   = {  20,  22,  26, 220 };
static const Color PANEL_EDGE   = { 110, 110, 120, 255 };
static const Color BUTTON_FILL  = {  55,  60,  70, 255 };
static const Color BUTTON_HOVER = {  80,  88, 102, 255 };

static struct {
    float   scale;
    Vector2 mouse;
    bool    pressed[BUTTONS], released[BUTTONS];
    Vector2 press_pos[BUTTONS];          // where each button last went down

    // Drag state
    bool    offered;                     // a press landed on something draggable
    bool    active;                      // ...and the mouse has moved: we are dragging
    bool    dropped;                     // released this frame while dragging
    bool    drop_taken;                  // a UI_DropOn already claimed this release
    int     payload, button;
    char    ghost[64];

    char    tooltip[128];

    // Keyboard focus: which text box gets the typing (0 = none)
    int     focus;
    bool    focus_seen;                  // the focused box was drawn this frame
    float   caret_time;
} ui;

static bool Inside(Rectangle r, Vector2 p) {
    return p.x >= r.x && p.x < r.x + r.width && p.y >= r.y && p.y < r.y + r.height;
}

void UI_Begin(void) {
    ui.scale = (float)GetScreenHeight() / DESIGN_HEIGHT;
    if (ui.scale < 0.5f) ui.scale = 0.5f;
    ui.mouse = GetMousePosition();
    for (int b = 0; b < BUTTONS; b++) {
        ui.pressed[b]  = IsMouseButtonPressed(b);
        ui.released[b] = IsMouseButtonReleased(b);
        if (ui.pressed[b]) ui.press_pos[b] = ui.mouse;
    }
    ui.tooltip[0] = '\0';
    ui.ghost[0]   = '\0';
    if (!ui.focus_seen) ui.focus = 0;    // its box went away (the screen changed)
    ui.focus_seen = false;
    ui.caret_time += GetFrameTime();

    // A drop lasts exactly one frame
    if (ui.dropped) { ui.dropped = false; ui.offered = false; ui.active = false; }
    ui.drop_taken = false;

    if (ui.offered) {
        int b = ui.button;
        if (!ui.active) {
            float dx = ui.mouse.x - ui.press_pos[b].x, dy = ui.mouse.y - ui.press_pos[b].y;
            if (dx * dx + dy * dy > DRAG_THRESHOLD * DRAG_THRESHOLD) ui.active = true;
        }
        if (ui.released[b]) {
            if (ui.active) ui.dropped = true;            // the drop happens this frame
            else           ui.offered = false;           // it was only a click
        }
    }
}

float UI_Scale(void)      { return ui.scale; }
float UI_Px(float v)      { return v * ui.scale; }
bool  UI_ShiftDown(void)  { return IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT); }

// ---------- Drawing ----------

void UI_Panel(Rectangle r) {
    DrawRectangleRec(r, PANEL_FILL);
    DrawRectangleLinesEx(r, UI_Px(1.0f) < 1.0f ? 1.0f : UI_Px(1.0f), PANEL_EDGE);
}

void UI_Label(const char *text, float x, float y, float size, Color c) {
    DrawText(text, (int)x, (int)y, (int)UI_Px(size), c);
}

void UI_LabelCentered(const char *text, Rectangle r, float size, Color c) {
    int px = (int)UI_Px(size);
    int w  = MeasureText(text, px);
    DrawText(text, (int)(r.x + (r.width - w) / 2), (int)(r.y + (r.height - px) / 2), px, c);
}

void UI_Tooltip(const char *text) { snprintf(ui.tooltip, sizeof ui.tooltip, "%s", text); }

// ---------- Mouse ----------

bool UI_MouseOver(Rectangle r) { return Inside(r, ui.mouse); }

bool UI_Clicked(Rectangle r, int button) {
    if (button < 0 || button >= BUTTONS || !ui.released[button]) return false;
    if (ui.dropped && ui.button == button) return false;     // that release ended a drag
    return Inside(r, ui.press_pos[button]) && Inside(r, ui.mouse);
}

bool UI_Button(Rectangle r, const char *text) {
    bool over = UI_MouseOver(r);
    DrawRectangleRec(r, over ? BUTTON_HOVER : BUTTON_FILL);
    DrawRectangleLinesEx(r, 1.0f, PANEL_EDGE);
    UI_LabelCentered(text, r, 10.0f, RAYWHITE);
    return UI_Clicked(r, MOUSE_BUTTON_LEFT);
}

// ---------- Text, checkboxes and sliders ----------

bool UI_TextBox(Rectangle r, int id, char *buf, int cap) {
    bool focused = ui.focus == id;
    if (ui.pressed[MOUSE_BUTTON_LEFT]) {                    // a click picks (or drops) the focus
        if (Inside(r, ui.mouse)) { ui.focus = id; focused = true; ui.caret_time = 0; }
        else if (focused)        { ui.focus = 0;  focused = false; }
    }
    if (focused) ui.focus_seen = true;

    bool enter = false;
    if (focused) {
        int len = (int)strlen(buf);
        for (int ch = GetCharPressed(); ch > 0; ch = GetCharPressed())
            if (ch >= 32 && ch < 127 && len < cap - 1) { buf[len++] = (char)ch; buf[len] = '\0'; ui.caret_time = 0; }
        if ((IsKeyPressed(KEY_BACKSPACE) || IsKeyPressedRepeat(KEY_BACKSPACE)) && len > 0) {
            buf[--len] = '\0';
            ui.caret_time = 0;
        }
        if (IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_KP_ENTER)) enter = true;
    }

    DrawRectangleRec(r, (Color){ 10, 10, 14, 255 });
    DrawRectangleLinesEx(r, 1.0f, focused ? RAYWHITE : PANEL_EDGE);
    int size = (int)UI_Px(10.0f);
    float pad = UI_Px(4.0f);
    BeginScissorMode((int)r.x, (int)r.y, (int)r.width, (int)r.height);
    int w = MeasureText(buf, size);
    float x = r.x + pad;
    if (x + w > r.x + r.width - pad * 2) x = r.x + r.width - pad * 2 - w;   // keep the end in view
    float y = r.y + (r.height - size) / 2;
    DrawText(buf, (int)x, (int)y, size, RAYWHITE);
    if (focused && fmodf(ui.caret_time, 1.0f) < 0.5f)       // blinking caret
        DrawRectangle((int)(x + w + 1), (int)y, (int)UI_Px(1.0f) + 1, size, RAYWHITE);
    EndScissorMode();
    return enter;
}

bool UI_Checkbox(Rectangle r, const char *text, bool *value) {
    Rectangle box = { r.x, r.y + (r.height - UI_Px(12)) / 2, UI_Px(12), UI_Px(12) };
    bool over = UI_MouseOver(r);
    DrawRectangleRec(box, over ? BUTTON_HOVER : BUTTON_FILL);
    DrawRectangleLinesEx(box, 1.0f, PANEL_EDGE);
    if (*value) DrawRectangle((int)(box.x + UI_Px(3)), (int)(box.y + UI_Px(3)), (int)UI_Px(6), (int)UI_Px(6), RAYWHITE);
    UI_Label(text, box.x + box.width + UI_Px(6), r.y + (r.height - UI_Px(10)) / 2, 10.0f, RAYWHITE);
    if (UI_Clicked(r, MOUSE_BUTTON_LEFT)) { *value = !*value; return true; }
    return false;
}

bool UI_Slider(Rectangle r, int id, const char *text, float *value, float min, float max) {
    float track_y = r.y + r.height * 0.7f;
    Rectangle track = { r.x, track_y - UI_Px(2), r.width, UI_Px(4) };
    bool changed = false;
    if (ui.pressed[MOUSE_BUTTON_LEFT] && Inside(r, ui.mouse)) ui.focus = -id;   // dragging this slider
    if (ui.focus == -id) {
        ui.focus_seen = true;
        if (IsMouseButtonDown(MOUSE_BUTTON_LEFT)) {
            float t = (ui.mouse.x - r.x) / r.width;
            t = t < 0 ? 0 : t > 1 ? 1 : t;
            float v = min + t * (max - min);
            if (v != *value) { *value = v; changed = true; }
        } else {
            ui.focus = 0;
        }
    }
    float t = (max > min) ? (*value - min) / (max - min) : 0;
    DrawRectangleRec(track, BUTTON_FILL);
    DrawRectangleRec((Rectangle){ track.x, track.y, track.width * t, track.height }, BUTTON_HOVER);
    DrawCircle((int)(r.x + r.width * t), (int)track_y, UI_Px(5), UI_MouseOver(r) || ui.focus == -id ? RAYWHITE : LIGHTGRAY);
    UI_Label(text, r.x, r.y, 10.0f, RAYWHITE);
    return changed;
}

bool UI_TextFocused(void) { return ui.focus > 0; }

// ---------- Drag and drop ----------

void UI_DragOffer(Rectangle r, int button, int payload) {
    if (button < 0 || button >= BUTTONS || !ui.pressed[button]) return;
    if (ui.offered || !Inside(r, ui.mouse)) return;
    ui.offered = true;
    ui.active  = false;
    ui.payload = payload;
    ui.button  = button;
}

bool UI_Dragging(int *payload, int *button) {
    if (!ui.active || ui.dropped) return false;
    if (payload) *payload = ui.payload;
    if (button)  *button  = ui.button;
    return true;
}

bool UI_DropOn(Rectangle r, int *payload, int *button) {
    if (!ui.dropped || ui.drop_taken || !Inside(r, ui.mouse)) return false;
    ui.drop_taken = true;
    if (payload) *payload = ui.payload;
    if (button)  *button  = ui.button;
    return true;
}

bool UI_DropNowhere(int *payload, int *button) {
    if (!ui.dropped || ui.drop_taken) return false;
    ui.drop_taken = true;
    if (payload) *payload = ui.payload;
    if (button)  *button  = ui.button;
    return true;
}

void UI_DragGhost(const char *text) { snprintf(ui.ghost, sizeof ui.ghost, "%s", text); }

// ---------- End of frame: things drawn on top of everything ----------

static void DrawTag(const char *text, float x, float y, Color fill) {
    int size = (int)UI_Px(10.0f);
    int w = MeasureText(text, size);
    float pad = UI_Px(3.0f);
    Rectangle box = { x, y, w + 2 * pad, size + 2 * pad };
    if (box.x + box.width > GetScreenWidth()) box.x = GetScreenWidth() - box.width;
    DrawRectangleRec(box, fill);
    DrawRectangleLinesEx(box, 1.0f, PANEL_EDGE);
    DrawText(text, (int)(box.x + pad), (int)(box.y + pad), size, RAYWHITE);
}

void UI_End(void) {
    if (ui.active && !ui.dropped && ui.ghost[0])
        DrawTag(ui.ghost, ui.mouse.x + UI_Px(8), ui.mouse.y + UI_Px(8), (Color){ 60, 60, 70, 230 });
    else if (ui.tooltip[0])
        DrawTag(ui.tooltip, ui.mouse.x + UI_Px(12), ui.mouse.y + UI_Px(12), (Color){ 10, 10, 14, 235 });
}
