#include "editor.h"
#include "dock.h"
#include "raygui.h"
#include <rlgl.h>
#include <raymath.h>
#include <math.h>
#include <stdio.h>

// The 3D view. Hold the right mouse button to look around and fly with W A S D (Q down,
// E up, Shift faster, wheel changes the speed). Without it, the wheel moves forward and
// back and the middle button pans. F frames the terrain.

static Camera3D cam;
static float yaw = -2.35f, pitch = -0.45f, speed = 30.0f;
static RenderTexture2D rt;
static Rectangle rect;              // where the view is on screen this frame
static bool has_rect, hovered, flying, panning;
static Vector2 grab_pos;           // where the cursor was when flying began: put back after
static int  settle;                 // frames to ignore the mouse after capturing it (its first move is a jump)

static const Color SKY = { 150, 182, 214, 255 };

static Vector3 forward(void) {
    return (Vector3){ cosf(pitch) * cosf(yaw), sinf(pitch), cosf(pitch) * sinf(yaw) };
}

void Viewport_Init(void) {
    cam = (Camera3D){ .position = { -40, 60, -40 }, .up = { 0, 1, 0 }, .fovy = 60, .projection = CAMERA_PERSPECTIVE };
    cam.target = Vector3Add(cam.position, forward());
    Terrain_SetFog(SKY, 0.0012f);
}

void Viewport_Shutdown(void) {
    if (rt.id) UnloadRenderTexture(rt);
    rt.id = 0;
}

void Viewport_FocusOn(Vector3 target) {
    Vector3 back = Vector3Scale(forward(), -fmaxf(60.0f, speed * 2.0f));
    cam.position = Vector3Add(target, back);
    cam.target = target;
}

void Viewport_Size(int *w, int *h) {
    *w = has_rect ? (int)rect.width : 1;
    *h = has_rect ? (int)rect.height : 1;
}

bool    Viewport_Hovered(void) { return hovered; }
bool    Viewport_Flying(void)  { return flying; }
Vector3 Viewport_Eye(void)     { return cam.position; }

Ray Viewport_MouseRay(void) {
    Vector2 m = GetMousePosition();
    return GetScreenToWorldRayEx((Vector2){ m.x - rect.x, m.y - rect.y }, cam, (int)rect.width, (int)rect.height);
}

// The dock decides where the view is; the panel callback reports it for the next frame
void Viewport_Panel(Rectangle content, void *user) {
    (void)user;
    rect = content;
    has_rect = content.width >= 8 && content.height >= 8;
    if (!has_rect || !rt.id) return;
    DrawTextureRec(rt.texture, (Rectangle){ 0, 0, (float)rt.texture.width, -(float)rt.texture.height },
                   (Vector2){ content.x, content.y }, WHITE);

    // Play / Stop, top right
    bool playing = Play_IsPlaying();
    Rectangle pb = { content.x + content.width - 130, content.y + 8, 120, 30 };
    if (GuiButton(pb, playing ? "Stop (F5)" : "Play (F5)")) Play_Toggle();
    if (playing) {
        DrawRectangleLinesEx(content, 3, (Color){ 230, 80, 70, 255 });
        return;                                  // the game draws its own information
    }

    char info[160];
    snprintf(info, sizeof info, "%d FPS   %d tiles   fly speed %.0f m/s", GetFPS(), Terrain_TilesDrawn(), speed);
    Ed_Text(info, content.x + 10, content.y + 8, (Color){ 20, 24, 30, 220 });
    if (!flying)
        Ed_Text("Right mouse + WASD: fly    Wheel: move    Middle: pan    F: frame terrain",
                content.x + 10, content.y + content.height - 28, (Color){ 20, 24, 30, 200 });
}

void Viewport_Frame(Terrain *t) {
    Vector2 m = GetMousePosition();
    if (Play_IsPlaying()) {
        hovered = false;
        if (flying) { flying = false; panning = false; }
        return;
    }
    bool inside = has_rect && CheckCollisionPointRec(m, rect);
    hovered = inside && !Dock_Busy() && !GuiIsLocked();
    float dt = GetFrameTime();

    // Look and fly
    if (!flying && hovered && IsMouseButtonPressed(MOUSE_BUTTON_RIGHT)) { flying = true; settle = 3; grab_pos = m; DisableCursor(); }
    if (flying && !IsMouseButtonDown(MOUSE_BUTTON_RIGHT)) { flying = false; EnableCursor(); SetMousePosition((int)grab_pos.x, (int)grab_pos.y); }
    if (flying) {
        Vector2 d = GetMouseDelta();
        if (settle > 0) { settle--; d = (Vector2){ 0, 0 }; }
        yaw += d.x * 0.0035f;
        pitch = Clamp(pitch - d.y * 0.0035f, -1.55f, 1.55f);
        float wheel = GetMouseWheelMove();
        if (wheel != 0) speed = Clamp(speed * (wheel > 0 ? 1.25f : 0.8f), 2.0f, 600.0f);
        Vector3 f = forward(), r = Vector3Normalize(Vector3CrossProduct(f, (Vector3){ 0, 1, 0 }));
        Vector3 move = { 0 };
        if (IsKeyDown(KEY_W)) move = Vector3Add(move, f);
        if (IsKeyDown(KEY_S)) move = Vector3Subtract(move, f);
        if (IsKeyDown(KEY_D)) move = Vector3Add(move, r);
        if (IsKeyDown(KEY_A)) move = Vector3Subtract(move, r);
        if (IsKeyDown(KEY_E)) move.y += 1;
        if (IsKeyDown(KEY_Q)) move.y -= 1;
        float k = speed * dt * (IsKeyDown(KEY_LEFT_SHIFT) ? 3.0f : 1.0f);
        cam.position = Vector3Add(cam.position, Vector3Scale(move, k));
    } else if (hovered) {
        float wheel = GetMouseWheelMove();
        if (wheel != 0 && !IsKeyDown(KEY_LEFT_CONTROL)) cam.position = Vector3Add(cam.position, Vector3Scale(forward(), wheel * speed * 0.25f));
        if (IsMouseButtonPressed(MOUSE_BUTTON_MIDDLE)) panning = true;
    }
    if (panning) {
        if (!IsMouseButtonDown(MOUSE_BUTTON_MIDDLE)) panning = false;
        Vector2 d = GetMouseDelta();
        Vector3 f = forward(), r = Vector3Normalize(Vector3CrossProduct(f, (Vector3){ 0, 1, 0 }));
        Vector3 u = Vector3CrossProduct(r, f);
        float k = speed * 0.004f;
        cam.position = Vector3Add(cam.position, Vector3Add(Vector3Scale(r, -d.x * k), Vector3Scale(u, d.y * k)));
    }
    if (hovered && !flying && t && IsKeyPressed(KEY_F) && !Editor_TextEditing()) {
        Vector3 c = Terrain_Center(t);
        speed = fmaxf(30.0f, Terrain_Size(t) / 12.0f);
        Vector3 back = Vector3Scale(forward(), -Terrain_Size(t) * 0.8f);
        cam.position = Vector3Add(c, back);
    }
    cam.target = Vector3Add(cam.position, forward());
    cam.fovy = 60;
}

void Viewport_Render(Terrain *t) {
    if (!has_rect) return;
    int w = (int)rect.width, h = (int)rect.height;
    if (!rt.id || rt.texture.width != w || rt.texture.height != h) {
        if (rt.id) UnloadRenderTexture(rt);
        rt = LoadRenderTexture(w, h);
    }
    rlSetClipPlanes(0.1, 6000.0);      // big terrains reach well past the default 1 km
    BeginTextureMode(rt);
    if (Play_IsPlaying()) {
        Play_Draw(w, h);
        EndTextureMode();
        return;
    }
    ClearBackground(SKY);
    BeginMode3D(cam);
    if (t) {
        Terrain_Draw(t, cam.position);
        TerrainTool_Draw3D(t);
    } else {
        DrawGrid(40, 10.0f);
    }
    EndMode3D();
    EndTextureMode();
}
