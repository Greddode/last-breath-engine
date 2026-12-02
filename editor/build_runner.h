#ifndef EDITOR_BUILD_RUNNER_H
#define EDITOR_BUILD_RUNNER_H
#include <stdbool.h>

// Runs a build command (the project's "cmake --build ...") in the background, so the editor
// keeps drawing. Its output goes to the log a line at a time; lines that mention an error
// are logged as errors.
typedef enum { BUILD_IDLE, BUILD_RUNNING, BUILD_OK, BUILD_FAILED } BuildState;

bool       Build_Start(const char *command, const char *folder);   // false if one is running
BuildState Build_Poll(void);                 // call every frame; reads output, notices the end
bool       Build_TakeFinished(BuildState *result);   // true once, when a build has just ended
void       Build_Stop(void);                 // the editor is closing

#endif
