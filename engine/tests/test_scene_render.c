#include "test.h"
#include "engine/scene_render.h"
#include "engine/scene.h"
#include "engine/log.h"
#include <raymath.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <sys/utime.h>
#define utime _utime
#define utimbuf _utimbuf
#else
#include <utime.h>
#endif

#define EPS 1e-4

static void check_box(BoundingBox b, float x0, float y0, float z0, float x1, float y1, float z1, int line) {
    float got[6] = { b.min.x, b.min.y, b.min.z, b.max.x, b.max.y, b.max.z };
    float want[6] = { x0, y0, z0, x1, y1, z1 };
    for (int i = 0; i < 6; i++) {
        test_checks++;
        if (fabsf(got[i] - want[i]) > 1e-4f) {
            test_failures++;
            printf("    line %d: %s: box[%d] == %g, expected %g\n", line, test_current, i, got[i], want[i]);
        }
    }
}
#define CHECK_BOX(b, x0, y0, z0, x1, y1, z1) check_box((b), x0, y0, z0, x1, y1, z1, __LINE__)

static Entity with_model(World *w, const char *name, const char *path, Entity parent) {
    SceneIds ids = Scene_Register(w);
    Entity e = Scene_Create(w, name, parent);
    CModel *m = World_Add(w, e, CModel, ids.model);
    snprintf(m->path, sizeof m->path, "%s", path);
    return e;
}

static CTransform *xf(World *w, Entity e) { return World_GetRaw(w, e, World_FindComponent(w, "Transform")); }

static void write_text(const char *path, const char *text) {
    FILE *f = fopen(path, "wb");
    if (f) { fputs(text, f); fclose(f); }
}

static int errors_logged;
static void count_errors(bool error, const char *text, void *user) { (void)text; (void)user; errors_logged += error; }

TEST(cache_without_gpu) {
    Log_SetHook(count_errors, NULL);
    errors_logged = 0;
    ModelCache *c = ModelCache_Create("/nonexistent/project/", false);
    CHECK(ModelCache_Get(c, "") == NULL);
    CHECK(ModelCache_Get(c, "models/tree.glb") == NULL);           // gpu = false: never a Model
    CHECK_BOX(ModelCache_Bounds(c, ""), -0.5f, -0.5f, -0.5f, 0.5f, 0.5f, 0.5f);
    CHECK_BOX(ModelCache_Bounds(c, NULL), -0.5f, -0.5f, -0.5f, 0.5f, 0.5f, 0.5f);
    CHECK_BOX(ModelCache_Bounds(c, "models/tree.glb"), -0.5f, -0.5f, -0.5f, 0.5f, 0.5f, 0.5f);
    CHECK_EQ_INT(ModelCache_Count(c), 1);                           // "" is never cached
    ModelCache_Bounds(c, "models/tree.glb");                       // asked again: same entry
    ModelCache_ReloadChanged(c);                                   // still missing: not reloaded
    CHECK_EQ_INT(ModelCache_Count(c), 1);
    CHECK_EQ_INT(errors_logged, 1);                                // logged once per path
    char path[64];                                                 // many paths: the table grows
    for (int i = 0; i < 100; i++) {
        snprintf(path, sizeof path, "m%d.obj", i);
        ModelCache_Bounds(c, path);
    }
    CHECK_EQ_INT(ModelCache_Count(c), 101);
    snprintf(path, sizeof path, "m%d.obj", 42);                   // the caller's buffer is not kept
    memset(path, 'x', 10);
    CHECK_EQ_INT(ModelCache_Count(c), 101);
    ModelCache_Bounds(c, "m42.obj");
    CHECK_EQ_INT(ModelCache_Count(c), 101);
    ModelCache_ReloadChanged(c);                                   // nothing exists: nothing changes
    CHECK_EQ_INT(errors_logged, 101);
    Log_SetHook(NULL, NULL);
    ModelCache_Destroy(c);
}

TEST(bounds_from_files) {
    char dir[] = "/tmp/lb_scene_render_XXXXXX";
    const char *root = NULL;
#ifndef _WIN32
    root = mkdtemp(dir);
#endif
    if (!root) { printf("    (skipped: no temp dir)\n"); return; }
    char path[256];
    snprintf(path, sizeof path, "%s/box.gltf", root);
    // One mesh of bounds [-1,1]x[0,2]x[-1,1], placed by a child node at +y 3, scale 2 under a root moved +x 10
    write_text(path,
        "{\"asset\":{\"version\":\"2.0\"},"
        "\"accessors\":[{\"min\":[-1,0,-1],\"max\":[1,2,1]}],"
        "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0}}]}],"
        "\"nodes\":[{\"translation\":[10,0,0],\"children\":[1]},"
                   "{\"mesh\":0,\"translation\":[0,3,0],\"scale\":[2,2,2]}]}");
    snprintf(path, sizeof path, "%s/tri.obj", root);
    write_text(path, "# a triangle\nv 0 0 0\nv 4 1 0\nvn 0 0 1\nv 0 1 -3\nf 1 2 3\n");

    ModelCache *c = ModelCache_Create(root, false);
    CHECK_BOX(ModelCache_Bounds(c, "box.gltf"), 8, 3, -2, 12, 7, 2);
    CHECK_BOX(ModelCache_Bounds(c, "tri.obj"), 0, 0, -3, 4, 1, 0);

    // Changed on disk (with a different mtime): picked up by ReloadChanged
    write_text(path, "v -1 -1 -1\nv 1 1 1\n");
    struct utimbuf times = { 1000000, 1000000 };
    utime(path, &times);
    CHECK_BOX(ModelCache_Bounds(c, "tri.obj"), 0, 0, -3, 4, 1, 0);       // not until asked to
    ModelCache_ReloadChanged(c);
    CHECK_BOX(ModelCache_Bounds(c, "tri.obj"), -1, -1, -1, 1, 1, 1);

    // A file that appears later
    CHECK_BOX(ModelCache_Bounds(c, "late.obj"), -0.5f, -0.5f, -0.5f, 0.5f, 0.5f, 0.5f);
    snprintf(path, sizeof path, "%s/late.obj", root);
    write_text(path, "v 0 0 0\nv 2 2 2\n");
    ModelCache_ReloadChanged(c);
    CHECK_BOX(ModelCache_Bounds(c, "late.obj"), 0, 0, 0, 2, 2, 2);
    ModelCache_Destroy(c);

    const char *files[] = { "box.gltf", "tri.obj", "late.obj" };
    for (int i = 0; i < 3; i++) { snprintf(path, sizeof path, "%s/%s", root, files[i]); remove(path); }
    remove(root);
}

TEST(entity_bounds) {
    World *w = World_Create();
    ModelCache *c = ModelCache_Create(".", false);
    // Parent at x 10, turned 90° about y, scale 2; child at +x 1 with scale (1,2,1), unit cube
    Entity p = Scene_Create(w, "Parent", ENTITY_NULL);
    xf(w, p)->position = (Vector3){ 10, 0, 0 };
    xf(w, p)->rotation = QuaternionFromAxisAngle((Vector3){ 0, 1, 0 }, PI / 2);
    xf(w, p)->scale = (Vector3){ 2, 2, 2 };
    Entity ch = with_model(w, "Child", "", p);
    xf(w, ch)->position = (Vector3){ 1, 0, 0 };
    xf(w, ch)->scale = (Vector3){ 1, 2, 1 };
    // Turned 45°: the unit cube's AABB widens to ±√2/2 on x and z
    Entity r = with_model(w, "Turned", "missing.glb", ENTITY_NULL);
    xf(w, r)->position = (Vector3){ 0, 5, 0 };
    xf(w, r)->rotation = QuaternionFromAxisAngle((Vector3){ 0, 1, 0 }, PI / 4);
    Scene_UpdateTransforms(w);

    // Child corners: local x [0.5,1.5] y [-1,1] z [-0.5,0.5]; parent scale 2 -> x [1,3] y [-2,2] z [-1,1];
    // turn (+x -> -z): x [-1,1] z [-3,-1]; move +10 x.
    CHECK_BOX(Scene_EntityBounds(w, c, ch), 9, -2, -3, 11, 2, -1);
    float h = sqrtf(2) / 2;
    CHECK_BOX(Scene_EntityBounds(w, c, r), -h, 4.5f, -h, h, 5.5f, h);
    // No Model: a 0.5 m box at its world position (the parent's scale and turn do not matter)
    CHECK_BOX(Scene_EntityBounds(w, c, p), 9.75f, -0.25f, -0.25f, 10.25f, 0.25f, 0.25f);
    ModelCache_Destroy(c);
    World_Destroy(w);
}

TEST(picking) {
    World *w = World_Create();
    ModelCache *c = ModelCache_Create(".", false);
    Ray ray = { { 0, 0, -20 }, { 0, 0, 2 } };                     // along +z, not normalized
    float d = -1;
    CHECK(Scene_Pick(w, c, ray, &d) == ENTITY_NULL);               // empty world
    CHECK_NEAR(d, 0, 0);

    Entity far = with_model(w, "Far", "", ENTITY_NULL);
    xf(w, far)->position = (Vector3){ 0, 0, 10 };
    Entity near = with_model(w, "Near", "nothing.glb", ENTITY_NULL);
    xf(w, near)->position = (Vector3){ 0.3f, 0, 0 };
    Entity big = with_model(w, "Big", "", ENTITY_NULL);           // around the ray's start
    xf(w, big)->position = (Vector3){ 0, 0, -20 };
    xf(w, big)->scale = (Vector3){ 10, 10, 10 };
    Entity aside = with_model(w, "Aside", "", ENTITY_NULL);       // off the ray
    xf(w, aside)->position = (Vector3){ 3, 0, 5 };
    Entity marker = Scene_Create(w, "Marker", ENTITY_NULL);       // no Model: a 0.5 m box
    xf(w, marker)->position = (Vector3){ 0, 0.2f, 4 };
    Scene_UpdateTransforms(w);

    // From inside Big it is hit where the ray leaves it (z -15), before Near (z -0.5)
    CHECK(Scene_Pick(w, c, ray, &d) == big);
    CHECK_NEAR(d, 5, EPS);
    xf(w, big)->position = (Vector3){ 0, 0, -40 };                // Big moves behind the ray
    Scene_UpdateTransforms(w);
    CHECK(Scene_Pick(w, c, ray, &d) == near);
    CHECK_NEAR(d, 19.5, EPS);
    CHECK(Scene_Pick(w, c, ray, NULL) == near);                    // out_dist may be NULL

    // Starting inside Near: it is hit where the ray leaves it, before the Marker
    Ray inside = { { 0, 0, 0 }, { 0, 0, 1 } };
    CHECK(Scene_Pick(w, c, inside, &d) == near);
    CHECK_NEAR(d, 0.5, EPS);
    // Starting past Near: the Marker (no Model) is next, then Far
    Ray past = { { 0, 0, 1 }, { 0, 0, 1 } };
    CHECK(Scene_Pick(w, c, past, &d) == marker);
    CHECK_NEAR(d, 2.75, EPS);
    Scene_DestroyTree(w, marker);
    CHECK(Scene_Pick(w, c, past, &d) == far);
    CHECK_NEAR(d, 8.5, EPS);

    // Missing everything, and pointing away
    Ray miss = { { 0, 50, 0 }, { 1, 0, 0 } };
    CHECK(Scene_Pick(w, c, miss, &d) == ENTITY_NULL);
    Ray away = { { 0, 0, 20 }, { 0, 0, 1 } };
    CHECK(Scene_Pick(w, c, away, &d) == ENTITY_NULL);
    Ray zero = { { 0, 0, 0 }, { 0, 0, 0 } };
    CHECK(Scene_Pick(w, c, zero, &d) == ENTITY_NULL);
    // Sideways ray at x 3 hits only Aside
    Ray side = { { 3, 0, -20 }, { 0, 0, 1 } };
    CHECK(Scene_Pick(w, c, side, &d) == aside);
    CHECK_NEAR(d, 24.5, EPS);

    ModelCache_Destroy(c);
    World_Destroy(w);
}

TEST(draw_without_gpu) {
    World *w = World_Create();
    ModelCache *c = ModelCache_Create(".", false);
    with_model(w, "A", "a.glb", ENTITY_NULL);
    Scene_Draw(w, c);                                              // gpu = false: does nothing
    World *empty = World_Create();
    Scene_Draw(empty, c);                                          // no Model type registered
    CHECK(Scene_Pick(empty, c, (Ray){ { 0, 0, 0 }, { 1, 0, 0 } }, NULL) == ENTITY_NULL);
    World_Destroy(empty);
    ModelCache_Destroy(c);
    World_Destroy(w);
}

int main(void) {
    SetTraceLogLevel(LOG_WARNING);
    RUN(cache_without_gpu);
    RUN(bounds_from_files);
    RUN(entity_bounds);
    RUN(picking);
    RUN(draw_without_gpu);
    return TEST_RESULT();
}
