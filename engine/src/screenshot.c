#include "engine/screenshot.h"
#include "engine/log.h"
#include <raylib.h>
#include <stdio.h>
#include <time.h>

const char *Screenshot_Save(const char *folder) {
    static char path[512];   // returned to the caller, so it must outlive this function

    // 1. Make sure the folder exists (MakeDirectory works on Linux and Windows)
    if (!DirectoryExists(folder) && MakeDirectory(folder) != 0) {
        Log_Error("Screenshot: could not create folder '%s'", folder);
        return NULL;
    }

    // 2. Name it by date and time: sorts in order, and never matches an older file
    char stamp[32] = "unknown-time";
    time_t now = time(NULL);
    struct tm *t = localtime(&now);
    if (t) strftime(stamp, sizeof stamp, "%Y-%m-%d_%H-%M-%S", t);

    // 3. If that name is taken (two shots in one second), add _2, _3 ...
    snprintf(path, sizeof path, "%s/%s.png", folder, stamp);
    for (int n = 2; FileExists(path); n++) {
        if (n > 99) { Log_Error("Screenshot: too many in one second"); return NULL; }
        snprintf(path, sizeof path, "%s/%s_%d.png", folder, stamp, n);
    }

    // 4. Grab the screen and write it. (TakeScreenshot() can't be used: it drops the folder.)
    Image img = LoadImageFromScreen();
    bool ok = ExportImage(img, path);
    UnloadImage(img);
    if (!ok) { Log_Error("Screenshot: could not write '%s'", path); return NULL; }
    return path;
}
