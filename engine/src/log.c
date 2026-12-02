#include "engine/log.h"
#include <stdio.h>
#include <stdarg.h>

static FILE *file;    // optional copy of everything logged (Log_OpenFile)
static LogHook hook;  // optional listener (Log_SetHook)
static void   *hook_user;

void Log_SetHook(LogHook fn, void *user) { hook = fn; hook_user = user; }

static void vlog(const char *tag, const char *fmt, va_list args) {
    va_list copy, for_hook;
    va_copy(copy, args);
    va_copy(for_hook, args);
    printf("[%s] ", tag);
    vprintf(fmt, args);
    printf("\n");
    fflush(stdout);   // written out now, so the last lines survive a crash
    if (file) {
        fprintf(file, "[%s] ", tag);
        vfprintf(file, fmt, copy);
        fprintf(file, "\n");
        fflush(file);
    }
    va_end(copy);
    if (hook) {
        char text[1024];
        vsnprintf(text, sizeof text, fmt, for_hook);
        hook(tag[0] == 'E', text, hook_user);
    }
    va_end(for_hook);
}

void Log_Info(const char *fmt, ...) {
    va_list a; va_start(a, fmt); vlog("INFO", fmt, a); va_end(a);
}

void Log_Error(const char *fmt, ...) {
    va_list a; va_start(a, fmt); vlog("ERROR", fmt, a); va_end(a);
}

bool Log_OpenFile(const char *path) {
    Log_CloseFile();
    file = fopen(path, "w");          // a fresh log every run
    return file != NULL;
}

void Log_CloseFile(void) {
    if (file) fclose(file);
    file = NULL;
}