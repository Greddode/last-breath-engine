#include "editor.h"
#include "raygui.h"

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
