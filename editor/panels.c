#include "editor.h"
#include "raygui.h"
#include "engine/log.h"
#include <stdio.h>
#include <string.h>

// ---------- Log ----------

#define LOG_LINES 300
#define LOG_LEN   200

static char log_text[LOG_LINES][LOG_LEN];
static bool log_error[LOG_LINES];
static int  log_count, log_next;
static int  log_scroll;                  // lines up from the newest

static void on_log(bool error, const char *text, void *user) {
    (void)user;
    snprintf(log_text[log_next], LOG_LEN, "%s", text);
    log_error[log_next] = error;
    log_next = (log_next + 1) % LOG_LINES;
    if (log_count < LOG_LINES) log_count++;
}

void Panels_Init(void) { Log_SetHook(on_log, NULL); }

void Panels_LogPanel(Rectangle area, void *user) {
    (void)user;
    float lh = Ed_TextSize() + 4;
    int fit = (int)(area.height / lh);
    if (fit < 1) return;
    if (CheckCollisionPointRec(GetMousePosition(), area) && !GuiIsLocked()) {
        log_scroll += (int)GetMouseWheelMove() * 3;
    }
    int max_scroll = log_count > fit ? log_count - fit : 0;
    if (log_scroll < 0) log_scroll = 0;
    if (log_scroll > max_scroll) log_scroll = max_scroll;

    int shown = log_count < fit ? log_count : fit;
    for (int k = 0; k < shown; k++) {
        int age = log_scroll + (shown - 1 - k);                 // 0 = newest
        int i = ((log_next - 1 - age) % LOG_LINES + LOG_LINES) % LOG_LINES;
        Color c = log_error[i] ? (Color){ 240, 110, 100, 255 } : Ed_Color(TEXT_COLOR_NORMAL);
        Ed_Text(log_text[i], area.x, area.y + k * lh, c);
    }
    if (log_count == 0) Ed_Text("Messages from the engine and editor show here.", area.x, area.y, Ed_Color(TEXT_COLOR_DISABLED));
}

// ---------- Project ----------

static bool name_editing, version_editing;

void Panels_ProjectPanel(Rectangle area, void *user) {
    (void)user;
    if (!ed.has_project) return;
    Column c = Col_Begin(area);
    Col_Heading(&c, "Project");

    Rectangle row = Col_Row(&c, ROW_H);
    Ed_TextIn("Name", (Rectangle){ row.x, row.y, 90, row.height }, Ed_Color(TEXT_COLOR_NORMAL));
    char before[PROJECT_NAME_MAX];
    snprintf(before, sizeof before, "%s", ed.project.name);
    Ed_TextBox((Rectangle){ row.x + 90, row.y, row.width - 90, row.height }, ed.project.name, sizeof ed.project.name, &name_editing);
    if (strcmp(before, ed.project.name) != 0) ed.dirty = true;

    row = Col_Row(&c, ROW_H);
    Ed_TextIn("Version", (Rectangle){ row.x, row.y, 90, row.height }, Ed_Color(TEXT_COLOR_NORMAL));
    char vbefore[32];
    snprintf(vbefore, sizeof vbefore, "%s", ed.project.version);
    Ed_TextBox((Rectangle){ row.x + 90, row.y, row.width - 90, row.height }, ed.project.version, sizeof ed.project.version, &version_editing);
    if (strcmp(vbefore, ed.project.version) != 0) ed.dirty = true;

    Col_Heading(&c, "Folder");
    Ed_TextIn(ed.project.root, Col_Row(&c, ROW_H - 6), Ed_Color(TEXT_COLOR_DISABLED));
    Col_Heading(&c, "Start terrain");
    Ed_TextIn(ed.project.main_terrain[0] ? ed.project.main_terrain : "(none yet: saved on first save)",
              Col_Row(&c, ROW_H - 6), Ed_Color(TEXT_COLOR_DISABLED));

    Col_Gap(&c, 10);
    if (GuiButton(Col_Row(&c, ROW_H), ed.dirty ? "Save project (Ctrl+S)" : "Saved")) Editor_Save();
}
