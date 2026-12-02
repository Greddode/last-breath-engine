#ifndef ENGINE_SCREENSHOT_H
#define ENGINE_SCREENSHOT_H

// Saves the current screen as a PNG inside 'folder' (created if it doesn't exist).
// Files are named by local date and time, e.g. 2026-10-23_08-34-12.png, and a second
// shot in the same second gets _2, _3 ..., so an older screenshot is never replaced.
// Returns the saved path, or NULL on failure. Call it after a frame has been drawn.
const char *Screenshot_Save(const char *folder);

#endif
