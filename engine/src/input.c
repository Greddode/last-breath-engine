#include "engine/input.h"
#include "engine/log.h"
#include <raylib.h>

static int bindings[INPUT_MAX_ACTIONS][2];
static int bind_count[INPUT_MAX_ACTIONS];

static bool is_down(int code) {
    if (code >= 1000) return IsMouseButtonDown(code - 1000);
    return IsKeyDown(code);
}
static bool is_pressed(int code) {
    if (code >= 1000) return IsMouseButtonPressed(code - 1000);
    return IsKeyPressed(code);
}

void Input_Bind(int action, int key) {
    if (action < 0 || action >= INPUT_MAX_ACTIONS || bind_count[action] >= 2) {
        Log_Error("Input_Bind failed (action %d)", action);
        return;
    }
    bindings[action][bind_count[action]++] = key;
}

bool Input_Down(int action) {
    if (action < 0 || action >= INPUT_MAX_ACTIONS) return false;
    for (int i = 0; i < bind_count[action]; i++)
        if (is_down(bindings[action][i])) return true;
    return false;
}

bool Input_Pressed(int action) {
    if (action < 0 || action >= INPUT_MAX_ACTIONS) return false;
    for (int i = 0; i < bind_count[action]; i++)
        if (is_pressed(bindings[action][i])) return true;
    return false;
}

void Input_MouseDelta(float *dx, float *dy) {
    Vector2 d = GetMouseDelta();
    *dx = d.x;
    *dy = d.y;
}