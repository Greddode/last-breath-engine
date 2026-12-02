#include "editor.h"
#include "raygui.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

// ---------- Column layout ----------

Column Col_Begin(Rectangle area) { return (Column){ area, area.y }; }

Rectangle Col_Row(Column *c, float height) {
    Rectangle r = { c->area.x, c->y, c->area.width, height };
    c->y += height + 6;
    return r;
}

Rectangle Col_Split(Rectangle row, int parts, int index, float gap) {
    float w = (row.width - gap * (parts - 1)) / parts;
    return (Rectangle){ row.x + index * (w + gap), row.y, w, row.height };
}

void Col_Gap(Column *c, float height) { c->y += height; }

void Col_Heading(Column *c, const char *text) {
    Col_Gap(c, 4);
    Rectangle r = Col_Row(c, ROW_H - 6);
    Ed_TextIn(text, r, Ed_Color(BORDER_COLOR_FOCUSED));
    DrawRectangle((int)r.x, (int)(r.y + r.height), (int)r.width, 1, Ed_Color(LINE_COLOR));
    Col_Gap(c, 2);
}

// ---------- Text ----------

float Ed_TextSize(void) { return (float)GuiGetStyle(DEFAULT, TEXT_SIZE); }

void Ed_Text(const char *text, float x, float y, Color c) {
    DrawTextEx(GuiGetFont(), text, (Vector2){ x, y }, Ed_TextSize(), (float)GuiGetStyle(DEFAULT, TEXT_SPACING), c);
}

void Ed_TextIn(const char *text, Rectangle r, Color c) {
    Ed_Text(text, r.x, r.y + (r.height - Ed_TextSize()) * 0.5f, c);
}

Color Ed_Color(int property) { return GetColor((unsigned)GuiGetStyle(DEFAULT, property)); }

static bool editing_now, editing_last;

bool Editor_TextEditing(void) { return editing_last || editing_now; }

void Ed_FrameStart(void) { editing_last = editing_now; editing_now = false; }

bool Ed_TextBox(Rectangle r, char *text, int cap, bool *editing) {
    bool entered = false;
    if (GuiTextBox(r, text, cap, *editing)) {
        if (*editing && IsKeyPressed(KEY_ENTER)) entered = true;
        *editing = !*editing;
    }
    if (*editing) editing_now = true;
    return entered;
}

// ---------- Theme ----------

static int hex(Color c) { return ColorToInt(c); }

void Ed_ApplyTheme(void) {
    // A dark theme with one blue accent; DEFAULT values spread to every control
    GuiSetStyle(DEFAULT, BORDER_COLOR_NORMAL,   hex((Color){ 70, 74, 82, 255 }));
    GuiSetStyle(DEFAULT, BASE_COLOR_NORMAL,     hex((Color){ 44, 47, 53, 255 }));
    GuiSetStyle(DEFAULT, TEXT_COLOR_NORMAL,     hex((Color){ 214, 218, 224, 255 }));
    GuiSetStyle(DEFAULT, BORDER_COLOR_FOCUSED,  hex((Color){ 86, 156, 236, 255 }));
    GuiSetStyle(DEFAULT, BASE_COLOR_FOCUSED,    hex((Color){ 52, 62, 78, 255 }));
    GuiSetStyle(DEFAULT, TEXT_COLOR_FOCUSED,    hex((Color){ 236, 240, 246, 255 }));
    GuiSetStyle(DEFAULT, BORDER_COLOR_PRESSED,  hex((Color){ 120, 180, 248, 255 }));
    GuiSetStyle(DEFAULT, BASE_COLOR_PRESSED,    hex((Color){ 50, 96, 150, 255 }));
    GuiSetStyle(DEFAULT, TEXT_COLOR_PRESSED,    hex((Color){ 255, 255, 255, 255 }));
    GuiSetStyle(DEFAULT, BORDER_COLOR_DISABLED, hex((Color){ 58, 60, 66, 255 }));
    GuiSetStyle(DEFAULT, BASE_COLOR_DISABLED,   hex((Color){ 40, 42, 47, 255 }));
    GuiSetStyle(DEFAULT, TEXT_COLOR_DISABLED,   hex((Color){ 110, 114, 122, 255 }));
    GuiSetStyle(DEFAULT, BACKGROUND_COLOR,      hex((Color){ 33, 35, 40, 255 }));
    GuiSetStyle(DEFAULT, LINE_COLOR,            hex((Color){ 62, 66, 74, 255 }));
    GuiSetStyle(DEFAULT, TEXT_SIZE, 20);       // the built-in pixel font at exactly 2x: sharp
    GuiSetStyle(DEFAULT, TEXT_SPACING, 2);
    GuiSetStyle(SLIDER, TEXT_PADDING, 8);
    GuiSetStyle(TEXTBOX, TEXT_PADDING, 6);
}

// ---------- Number fields ----------
// Drag sideways to change (Shift: finer, Ctrl: coarser), or click without dragging to type.
// A field is known by where it is on screen, which is steady from frame to frame.

static unsigned drag_id, type_id;
static float    drag_start_value, drag_start_x;
static bool     drag_moved;
static char     type_buf[48];

static unsigned field_id(Rectangle r) { return ((unsigned)(r.x * 7.0f) * 73856093u) ^ ((unsigned)(r.y * 7.0f) * 19349663u) ^ 1u; }

bool Ed_DragFloat(Rectangle r, float *v, float step, float min, float max, const char *fmt) {
    unsigned id = field_id(r);
    float before = *v;
    if (step <= 0) step = 0.01f;
    if (type_id == id) {
        editing_now = true;
        if (IsKeyPressed(KEY_ESCAPE)) { type_id = 0; return false; }
        if (GuiTextBox(r, type_buf, sizeof type_buf, true)) {
            char *end;
            float nv = strtof(type_buf, &end);
            if (end != type_buf) *v = nv;
            type_id = 0;
        }
    } else {
        Vector2 m = GetMousePosition();
        bool over = CheckCollisionPointRec(m, r) && !GuiIsLocked();
        if (over && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
            drag_id = id; drag_start_value = *v; drag_start_x = m.x; drag_moved = false;
        }
        if (drag_id == id) {
            if (IsMouseButtonDown(MOUSE_BUTTON_LEFT)) {
                float dx = m.x - drag_start_x;
                if (fabsf(dx) > 3) drag_moved = true;
                if (drag_moved) {
                    float k = IsKeyDown(KEY_LEFT_SHIFT) ? 0.1f : IsKeyDown(KEY_LEFT_CONTROL) ? 10.0f : 1.0f;
                    *v = drag_start_value + dx * step * k;
                }
            } else {
                if (!drag_moved) { type_id = id; snprintf(type_buf, sizeof type_buf, fmt ? fmt : "%.3f", *v); }
                drag_id = 0;
            }
        }
        bool active = drag_id == id;
        DrawRectangleRec(r, Ed_Color(active ? BASE_COLOR_PRESSED : over ? BASE_COLOR_FOCUSED : BASE_COLOR_NORMAL));
        DrawRectangleLinesEx(r, 1, Ed_Color(over || active ? BORDER_COLOR_FOCUSED : BORDER_COLOR_NORMAL));
        char text[48];
        snprintf(text, sizeof text, fmt ? fmt : "%.3f", *v);
        float tw = (float)GuiGetTextWidth(text);
        if (tw > r.width - 8) Ed_TextIn(text, (Rectangle){ r.x + 4, r.y, r.width - 8, r.height }, Ed_Color(TEXT_COLOR_NORMAL));
        else Ed_TextIn(text, (Rectangle){ r.x + (r.width - tw) * 0.5f, r.y, tw, r.height }, Ed_Color(TEXT_COLOR_NORMAL));
        if (over || active) SetMouseCursor(MOUSE_CURSOR_RESIZE_EW);
    }
    if (min < max) *v = *v < min ? min : *v > max ? max : *v;
    return *v != before;
}

bool Ed_DragInt(Rectangle r, int *v, int min, int max) {
    float f = (float)*v;
    Ed_DragFloat(r, &f, 0.1f, (float)min, (float)max, "%.0f");
    int nv = (int)lroundf(f);
    if (min < max) nv = nv < min ? min : nv > max ? max : nv;
    bool changed = nv != *v;
    *v = nv;
    return changed;
}
