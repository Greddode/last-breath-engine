#ifndef ENGINE_UI_H
#define ENGINE_UI_H
#include <stdbool.h>
#include <raylib.h>

// A small immediate-mode UI: every frame the game calls widget functions, and each one draws
// itself and answers "was I clicked?" right away. No widget objects are stored anywhere.
//
// Sizes are written for a 450-pixel-tall window and scaled to the real one, so a layout
// looks the same at 800x450 and at 1920x1080. Use UI_Px() for your own sizes.
//
// Frame order:  UI_Begin()  ...widgets...  UI_End()  (UI_End draws the tooltip and drag ghost)

void  UI_Begin(void);
void  UI_End(void);
float UI_Scale(void);                 // 1.0 at 450 px tall
float UI_Px(float v);                 // v (designed at 450 px) in real pixels
bool  UI_ShiftDown(void);

// ---------- Drawing ----------

void UI_Panel(Rectangle r);                                         // dark box with a border
void UI_Label(const char *text, float x, float y, float size, Color c);
void UI_LabelCentered(const char *text, Rectangle r, float size, Color c);
void UI_Tooltip(const char *text);                                  // shown near the mouse this frame

// ---------- Mouse ----------

bool UI_MouseOver(Rectangle r);
// The button was pressed AND released inside r this frame, without a drag in between.
bool UI_Clicked(Rectangle r, int button);
// A labelled button; true when clicked with the left mouse button.
bool UI_Button(Rectangle r, const char *text);

// ---------- Text, checkboxes and sliders ----------
// Each text box needs its own id (any number above 0, the same every frame). Clicking it
// gives it the keyboard; clicking elsewhere takes it away. Returns true when Enter is pressed.
// Typing is plain printable ASCII; the caller checks what was typed is valid.
bool UI_TextBox(Rectangle r, int id, char *buf, int cap);
bool UI_TextFocused(void);            // a text box has the keyboard: don't treat keys as game keys
// A box and a label; click anywhere on r to flip *value. True when it changed.
bool UI_Checkbox(Rectangle r, const char *text, bool *value);
// A label over a track; drag to set *value between min and max. True while it changes.
bool UI_Slider(Rectangle r, int id, const char *text, float *value, float min, float max);

// ---------- Drag and drop ----------
// The game decides what is dragged: a small integer 'payload' (for example box * 64 + slot).
//   1. Every frame, for each thing that can be dragged: UI_DragOffer(rect, button, payload).
//      If that button goes down over rect, a drag may start (it begins once the mouse moves).
//   2. For each place it can be dropped: if (UI_DropOn(rect, &payload, &button)) { ... }
//   3. After all drop targets: UI_DropNowhere(...) is true if it was released anywhere else.
// While a drag is active, UI_End draws 'ghost' text under the mouse (set with UI_DragGhost).

void UI_DragOffer(Rectangle r, int button, int payload);
bool UI_Dragging(int *payload, int *button);
bool UI_DropOn(Rectangle r, int *payload, int *button);
bool UI_DropNowhere(int *payload, int *button);
void UI_DragGhost(const char *text);

#endif
