#include "build_runner.h"
#include "engine/log.h"
#include <stdio.h>
#include <string.h>

static BuildState state = BUILD_IDLE;
static bool       just_finished;
static char       line[1024];
static int        line_len;

static void emit_line(void) {
    line[line_len] = '\0';
    if (line_len > 0) {
        bool bad = strstr(line, "error") || strstr(line, "Error") || strstr(line, "undefined reference");
        if (bad) Log_Error("%s", line); else Log_Info("%s", line);
    }
    line_len = 0;
}

static void take_output(const char *buf, int n) {
    for (int i = 0; i < n; i++) {
        if (buf[i] == '\n' || buf[i] == '\r') emit_line();
        else if (line_len < (int)sizeof line - 1) line[line_len++] = buf[i];
    }
}

static void finish(bool ok) {
    emit_line();
    state = ok ? BUILD_OK : BUILD_FAILED;
    just_finished = true;
    if (ok) Log_Info("Build finished");
    else Log_Error("Build failed");
}

bool Build_TakeFinished(BuildState *result) {
    if (!just_finished) return false;
    just_finished = false;
    if (result) *result = state;
    return true;
}

#if defined(_WIN32)

// Windows: run it to the end right away (the editor pauses while it builds).
// TODO: a background process with CreateProcess and a pipe, like the POSIX version.
bool Build_Start(const char *command, const char *folder) {
    if (state == BUILD_RUNNING) return false;
    char cmd[2048];
    snprintf(cmd, sizeof cmd, "cd /d \"%s\" && %s 2>&1", folder, command);
    Log_Info("Building: %s", command);
    FILE *f = _popen(cmd, "r");
    if (!f) { finish(false); return true; }
    char buf[512];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) take_output(buf, (int)n);
    finish(_pclose(f) == 0);
    return true;
}

BuildState Build_Poll(void) { return state; }
void Build_Stop(void) {}

#else

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

static pid_t child = -1;
static int   out_fd = -1;

bool Build_Start(const char *command, const char *folder) {
    if (state == BUILD_RUNNING) return false;
    int fds[2];
    if (pipe(fds) != 0) { Log_Error("Build: no pipe"); return false; }
    pid_t pid = fork();
    if (pid < 0) { close(fds[0]); close(fds[1]); Log_Error("Build: could not start"); return false; }
    if (pid == 0) {                                  // the child: become the build command
        setpgid(0, 0);                               // its own group, so Build_Stop ends make/cc too
        dup2(fds[1], STDOUT_FILENO);
        dup2(fds[1], STDERR_FILENO);
        close(fds[0]); close(fds[1]);
        if (chdir(folder) != 0) _exit(127);
        execl("/bin/sh", "sh", "-c", command, (char *)NULL);
        _exit(127);
    }
    close(fds[1]);
    fcntl(fds[0], F_SETFL, fcntl(fds[0], F_GETFL) | O_NONBLOCK);
    child = pid;
    out_fd = fds[0];
    state = BUILD_RUNNING;
    line_len = 0;
    Log_Info("Building: %s", command);
    return true;
}

BuildState Build_Poll(void) {
    if (state != BUILD_RUNNING) return state;
    char buf[4096];
    for (;;) {
        ssize_t n = read(out_fd, buf, sizeof buf);
        if (n > 0) { take_output(buf, (int)n); continue; }
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;   // nothing more for now
        break;                                                           // closed: the build ended
    }
    int status = 0;
    pid_t r = waitpid(child, &status, WNOHANG);
    if (r == child) {
        ssize_t n;
        while ((n = read(out_fd, buf, sizeof buf)) > 0) take_output(buf, (int)n);
        close(out_fd);
        out_fd = -1;
        child = -1;
        finish(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    }
    return state;
}

void Build_Stop(void) {
    if (state != BUILD_RUNNING) return;
    kill(-child, SIGTERM);
    waitpid(child, NULL, 0);
    close(out_fd);
    child = -1;
    out_fd = -1;
    state = BUILD_IDLE;
}

#endif
