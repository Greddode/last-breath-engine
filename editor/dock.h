#ifndef EDITOR_DOCK_H
#define EDITOR_DOCK_H
#include <stdbool.h>
#include <raylib.h>
#include "engine/config.h"

// Docking panels for the editor, drawn with raygui.
//
// The window (below the menu bar) is split into four regions: left, right and bottom
// strips around a centre. Each region shows its panels as tabs. Drag a strip's inner edge
// to resize it. Drag a tab onto another region to move that panel there: while dragging,
// the four drop zones light up. A region with no visible panels takes no space.
//
// Every frame: Dock_Begin(area) works out the layout and handles the mouse. Then draw the
// rest of the UI, and finally Dock_End() draws the panels (each panel's callback gets the
// rectangle inside its frame) and the dragged tab on top.

typedef enum { DOCK_LEFT, DOCK_RIGHT, DOCK_BOTTOM, DOCK_CENTER, DOCK_REGIONS } DockRegion;

typedef void (*DockDrawFn)(Rectangle content, void *user);

// 'id' names the panel in the saved layout; it must stay the same between versions.
int   Dock_Add(const char *id, const char *title, DockRegion region, DockDrawFn fn, void *user);
void  Dock_SetVisible(int panel, bool visible);
bool  Dock_Visible(int panel);
void  Dock_Focus(int panel);                    // show it and make it its region's active tab
const char *Dock_Title(int panel);
int   Dock_Count(void);

void  Dock_Begin(Rectangle area);
void  Dock_End(void);
bool  Dock_Busy(void);                          // a resize or tab drag is under way
bool  Dock_ContentRect(int panel, Rectangle *out);   // where it was laid out this frame (if shown)

void  Dock_SaveLayout(Config *c);
void  Dock_LoadLayout(const Config *c);

#endif
