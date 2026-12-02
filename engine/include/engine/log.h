#ifndef ENGINE_LOG_H
#define ENGINE_LOG_H
#include <stdbool.h>

// Messages for the developer (and for bug reports). Always printed to the console; with
// Log_OpenFile, also written to a file, which matters on Windows where a released game
// has no console window.
void Log_Info(const char *fmt, ...);
void Log_Error(const char *fmt, ...);
bool Log_OpenFile(const char *path);   // starts the file empty
void Log_CloseFile(void);

// Also send every message to 'fn' (an editor's log panel, say). NULL stops it. 'error' is
// true for Log_Error. The text has no tag and no newline, and is only valid during the call.
typedef void (*LogHook)(bool error, const char *text, void *user);
void Log_SetHook(LogHook fn, void *user);

#endif