#include "editor.h"
#include <raymath.h>
#include <rlgl.h>
#include <math.h>
#include <string.h>

// Move, rotate and scale handles on the primary selection; a drag changes every selected
// entity (each about its own centre for rotate and scale). Hold Ctrl to snap: 0.5 m,
// 15 degrees, 0.1 scale. Shift with the scale handles scales evenly. A whole drag is one
// undo step. W / E / R pick the mode (viewport.c).

#define MAX_DRAG 256

static GizmoMode mode;
static int  hot = -1, active = -1;       // axis 0..2 under the mouse / being dragged
static Vector3 origin;                   // the gizmo's centre in the world
static float size;                       // its length in metres (steady on screen)
static float drag_start;                 // axis position or angle where the drag began
static Entity drag_e[MAX_DRAG];
static CTransform drag_t[MAX_DRAG];       // their transforms when the drag began
static Vector3 drag_world[MAX_DRAG];
static int drag_n;

static const Vector3 AXES[3] = { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } };
static const Color AXIS_COLORS[3] = { { 225, 70, 60, 255 }, { 90, 200, 70, 255 }, { 70, 130, 240, 255 } };

void      Gizmo_SetMode(GizmoMode m) { if (active < 0) mode = m; }
GizmoMode Gizmo_Mode(void)            { return mode; }
bool      Gizmo_Busy(void)            { return active >= 0; }

// Where along the line (o + t*axis) the ray passes closest
static float axis_param(Ray ray, Vector3 o, Vector3 axis, float *ray_dist) {
    Vector3 w = Vector3Subtract(o, ray.position);
    Vector3 d = Vector3Normalize(ray.direction);
    float b = Vector3DotProduct(axis, d), dd = Vector3DotProduct(axis, w), e = Vector3DotProduct(d, w);
    float den = 1 - b * b;
    if (fabsf(den) < 1e-5f) { if (ray_dist) *ray_dist = 1e30f; return 0; }
    float t = (b * e - dd) / den;                 // along the axis
    float s = (e - b * dd) / den;                 // along the ray
    if (ray_dist) {
        Vector3 pa = Vector3Add(o, Vector3Scale(axis, t)), pr = Vector3Add(ray.position, Vector3Scale(d, s));
        *ray_dist = s < 0 ? 1e30f : Vector3Distance(pa, pr);
    }
    return t;
}

static bool ray_plane(Ray ray, Vector3 o, Vector3 n, Vector3 *hit) {
    float den = Vector3DotProduct(n, ray.direction);
    if (fabsf(den) < 1e-6f) return false;
    float t = Vector3DotProduct(Vector3Subtract(o, ray.position), n) / den;
    if (t < 0) return false;
    *hit = Vector3Add(ray.position, Vector3Scale(ray.direction, t));
    return true;
}

static float ring_angle(Vector3 p, int axis) {
    Vector3 u = AXES[(axis + 1) % 3], v = AXES[(axis + 2) % 3];
    Vector3 d = Vector3Subtract(p, origin);
    return atan2f(Vector3DotProduct(d, v), Vector3DotProduct(d, u));
}

static int pick_handle(Ray ray) {
    int best = -1;
    float best_d = size * 0.09f;
    for (int a = 0; a < 3; a++) {
        if (mode == GIZMO_ROTATE) {
            Vector3 hit;
            if (!ray_plane(ray, origin, AXES[a], &hit)) continue;
            float d = fabsf(Vector3Distance(hit, origin) - size);
            if (d < best_d) { best_d = d; best = a; }
        } else {
            float rd, t = axis_param(ray, origin, AXES[a], &rd);
            if (t > 0.15f * size && t < 1.15f * size && rd < best_d) { best_d = rd; best = a; }
        }
    }
    return best;
}

static float snap(float v, float step) { return roundf(v / step) * step; }

static void begin_drag(Ray ray) {
    drag_n = Selection_Roots(drag_e, MAX_DRAG);
    for (int i = 0; i < drag_n; i++) {
        CTransform *t = World_GetRaw(ed.world, drag_e[i], ed.ids.transform);
        if (t) drag_t[i] = *t;
        drag_world[i] = Scene_WorldPosition(ed.world, drag_e[i]);
    }
    if (mode == GIZMO_ROTATE) {
        Vector3 hit;
        drag_start = ray_plane(ray, origin, AXES[active], &hit) ? ring_angle(hit, active) : 0;
    } else {
        drag_start = axis_param(ray, origin, AXES[active], NULL);
    }
}

// A world direction in the frame of e's parent
static Vector3 to_parent_frame(Entity e, Vector3 dir) {
    Entity p = Scene_Parent(ed.world, e);
    if (!p) return dir;
    Matrix inv = MatrixInvert(Scene_WorldMatrix(ed.world, p));
    inv.m12 = inv.m13 = inv.m14 = 0;
    return Vector3Normalize(Vector3Transform(dir, inv));
}

static void apply_drag(Ray ray) {
    bool ctrl = IsKeyDown(KEY_LEFT_CONTROL) || IsKeyDown(KEY_RIGHT_CONTROL);
    bool shift = IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT);
    float amount;
    if (mode == GIZMO_ROTATE) {
        Vector3 hit;
        if (!ray_plane(ray, origin, AXES[active], &hit)) return;
        amount = ring_angle(hit, active) - drag_start;
        if (ctrl) amount = snap(amount, 15 * DEG2RAD);
    } else {
        amount = axis_param(ray, origin, AXES[active], NULL) - drag_start;
        if (mode == GIZMO_MOVE && ctrl) amount = snap(amount, 0.5f);
    }
    for (int i = 0; i < drag_n; i++) {
        CTransform *t = World_GetRaw(ed.world, drag_e[i], ed.ids.transform);
        if (!t) continue;
        CTransform before = *t;
        *t = drag_t[i];
        if (mode == GIZMO_MOVE) {
            Vector3 p = Vector3Add(drag_world[i], Vector3Scale(AXES[active], amount));
            Scene_SetWorldPosition(ed.world, drag_e[i], p);
        } else if (mode == GIZMO_ROTATE) {
            Vector3 axis = to_parent_frame(drag_e[i], AXES[active]);
            t->rotation = QuaternionNormalize(QuaternionMultiply(QuaternionFromAxisAngle(axis, amount), drag_t[i].rotation));
        } else {
            float f = 1 + amount / size;
            if (f < 0.01f) f = 0.01f;
            if (ctrl) f = fmaxf(0.1f, snap(f, 0.1f));
            if (shift) t->scale = Vector3Scale(drag_t[i].scale, f);
            else if (active == 0) t->scale.x = drag_t[i].scale.x * f;
            else if (active == 1) t->scale.y = drag_t[i].scale.y * f;
            else t->scale.z = drag_t[i].scale.z * f;
        }
        History_Values(drag_e[i], ed.ids.transform, &before, t, sizeof *t);
    }
}

bool Gizmo_Frame(Camera3D cam, Ray mouse, bool hovered) {
    Entity e = Selection_Primary();
    if (!e || !ed.world) { hot = active = -1; return false; }
    origin = Scene_WorldPosition(ed.world, e);
    size = Vector3Distance(cam.position, origin) * 0.16f;
    if (size < 0.05f) size = 0.05f;
    if (active >= 0) {
        if (!IsMouseButtonDown(MOUSE_BUTTON_LEFT)) { active = -1; return true; }
        apply_drag(mouse);
        Scene_UpdateTransforms(ed.world);
        return true;
    }
    hot = hovered ? pick_handle(mouse) : -1;
    if (hot >= 0 && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
        active = hot;
        begin_drag(mouse);
        return true;
    }
    return hot >= 0;
}

void Gizmo_Draw3D(Camera3D cam) {
    (void)cam;
    if (!Selection_Primary() || !ed.world) return;
    rlDrawRenderBatchActive();
    rlDisableDepthTest();
    for (int a = 0; a < 3; a++) {
        bool lit = a == active || (active < 0 && a == hot);
        Color c = lit ? (Color){ 250, 220, 60, 255 } : AXIS_COLORS[a];
        if (mode == GIZMO_ROTATE) {
            // A ring around the axis
            Vector3 u = AXES[(a + 1) % 3], v = AXES[(a + 2) % 3];
            Vector3 prev = Vector3Add(origin, Vector3Scale(u, size));
            for (int k = 1; k <= 48; k++) {
                float ang = k * 2 * PI / 48;
                Vector3 p = Vector3Add(origin, Vector3Add(Vector3Scale(u, cosf(ang) * size), Vector3Scale(v, sinf(ang) * size)));
                DrawLine3D(prev, p, c);
                prev = p;
            }
        } else {
            Vector3 tip = Vector3Add(origin, Vector3Scale(AXES[a], size));
            DrawCylinderEx(origin, tip, size * 0.012f, size * 0.012f, 6, c);
            if (mode == GIZMO_MOVE) DrawCylinderEx(tip, Vector3Add(tip, Vector3Scale(AXES[a], size * 0.18f)), size * 0.05f, 0, 10, c);
            else DrawCube(tip, size * 0.08f, size * 0.08f, size * 0.08f, c);
        }
    }
    DrawSphere(origin, size * 0.03f, RAYWHITE);
    rlDrawRenderBatchActive();
    rlEnableDepthTest();
}
