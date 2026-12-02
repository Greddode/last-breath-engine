#ifndef ENGINE_APP_H
#define ENGINE_APP_H
#include <stdbool.h>
#include "engine/ecs.h"

typedef struct {
    const char *title;
    int width, height, target_fps;
    bool resizable;                 // the player may resize the window (then min_* apply)
    int  min_width, min_height;
    void (*on_init)(World *w);
    void (*on_update)(World *w, float dt);
    void (*on_draw)(World *w);
    void (*on_shutdown)(World *w);
    // The window's close button (or Alt+F4) was pressed. Return false to keep running, e.g.
    // to ask about unsaved work first; NULL = always close. App_RequestQuit always quits.
    bool (*on_close_requested)(World *w);
} AppConfig;

int  App_Run(const AppConfig *cfg);
void App_RequestQuit(void);   // the loop ends after the current frame

#endif
