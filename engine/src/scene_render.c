#include "engine/scene_render.h"
#include "engine/scene.h"
#include "engine/log.h"
#include "cJSON.h"
#include <raymath.h>
#include <float.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---------- Boxes ----------

static const BoundingBox UNIT_CUBE = { { -0.5f, -0.5f, -0.5f }, { 0.5f, 0.5f, 0.5f } };
static const BoundingBox EMPTY_BOX = { { FLT_MAX, FLT_MAX, FLT_MAX }, { -FLT_MAX, -FLT_MAX, -FLT_MAX } };

static bool box_empty(BoundingBox b) { return b.min.x > b.max.x; }

static void box_add(BoundingBox *b, Vector3 p) {
    b->min = Vector3Min(b->min, p);
    b->max = Vector3Max(b->max, p);
}

// The AABB of a box's 8 corners put through m
static BoundingBox box_transform(BoundingBox b, Matrix m) {
    BoundingBox out = EMPTY_BOX;
    for (int i = 0; i < 8; i++) {
        Vector3 p = { (i & 1) ? b.max.x : b.min.x, (i & 2) ? b.max.y : b.min.y, (i & 4) ? b.max.z : b.min.z };
        box_add(&out, Vector3Transform(p, m));
    }
    return out;
}

// ---------- Bounds from a file, without GL ----------

static char *read_file(const char *path, size_t *out_len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    char *buf = NULL;
    if (fseek(f, 0, SEEK_END) == 0) {
        long len = ftell(f);
        if (len >= 0 && fseek(f, 0, SEEK_SET) == 0 && (buf = malloc((size_t)len + 1))) {
            if (fread(buf, 1, (size_t)len, f) != (size_t)len) { free(buf); buf = NULL; }
            else { buf[len] = 0; *out_len = (size_t)len; }
        }
    }
    fclose(f);
    return buf;
}

static bool json_vec3(const cJSON *a, Vector3 *out) {
    if (cJSON_GetArraySize(a) < 3) return false;
    float v[3];
    for (int i = 0; i < 3; i++) {
        const cJSON *x = cJSON_GetArrayItem(a, i);
        if (!cJSON_IsNumber(x)) return false;
        v[i] = (float)x->valuedouble;
    }
    *out = (Vector3){ v[0], v[1], v[2] };
    return true;
}

// A glTF node's own matrix: "matrix" (column-major, as raylib's), else T * R * S
static Matrix gltf_local(const cJSON *node) {
    const cJSON *mat = cJSON_GetObjectItemCaseSensitive(node, "matrix");
    if (cJSON_GetArraySize(mat) == 16) {
        float a[16];
        for (int i = 0; i < 16; i++) a[i] = (float)cJSON_GetNumberValue(cJSON_GetArrayItem(mat, i));
        return (Matrix){ a[0], a[4], a[8], a[12], a[1], a[5], a[9], a[13],
                         a[2], a[6], a[10], a[14], a[3], a[7], a[11], a[15] };
    }
    Vector3 t = { 0, 0, 0 }, s = { 1, 1, 1 };
    Quaternion r = { 0, 0, 0, 1 };
    json_vec3(cJSON_GetObjectItemCaseSensitive(node, "translation"), &t);
    json_vec3(cJSON_GetObjectItemCaseSensitive(node, "scale"), &s);
    const cJSON *rot = cJSON_GetObjectItemCaseSensitive(node, "rotation");
    if (cJSON_GetArraySize(rot) == 4) {
        r = (Quaternion){ (float)cJSON_GetNumberValue(cJSON_GetArrayItem(rot, 0)),
                          (float)cJSON_GetNumberValue(cJSON_GetArrayItem(rot, 1)),
                          (float)cJSON_GetNumberValue(cJSON_GetArrayItem(rot, 2)),
                          (float)cJSON_GetNumberValue(cJSON_GetArrayItem(rot, 3)) };
    }
    return MatrixMultiply(MatrixMultiply(MatrixScale(s.x, s.y, s.z), QuaternionToMatrix(QuaternionNormalize(r))),
                          MatrixTranslate(t.x, t.y, t.z));
}

// A glTF mesh's bounds: its primitives' POSITION accessors' min/max (required by glTF)
static BoundingBox gltf_mesh_box(const cJSON *gltf, int mesh) {
    BoundingBox box = EMPTY_BOX;
    const cJSON *accessors = cJSON_GetObjectItemCaseSensitive(gltf, "accessors");
    const cJSON *m = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(gltf, "meshes"), mesh);
    const cJSON *prim;
    cJSON_ArrayForEach(prim, cJSON_GetObjectItemCaseSensitive(m, "primitives")) {
        const cJSON *attrs = cJSON_GetObjectItemCaseSensitive(prim, "attributes");
        const cJSON *pos = cJSON_GetObjectItemCaseSensitive(attrs, "POSITION");
        if (!cJSON_IsNumber(pos)) continue;
        const cJSON *acc = cJSON_GetArrayItem(accessors, pos->valueint);
        Vector3 lo, hi;
        if (json_vec3(cJSON_GetObjectItemCaseSensitive(acc, "min"), &lo) &&
            json_vec3(cJSON_GetObjectItemCaseSensitive(acc, "max"), &hi)) {
            box_add(&box, lo);
            box_add(&box, hi);
        }
    }
    return box;
}

// Like raylib's glTF loader: every node with a mesh, placed by its world matrix (meshes
// no node uses are taken as they are when no node has a mesh)
static BoundingBox gltf_bounds(const char *json, size_t len) {
    BoundingBox box = EMPTY_BOX;
    cJSON *gltf = cJSON_ParseWithLength(json, len);
    if (!gltf) return box;
    const cJSON *nodes = cJSON_GetObjectItemCaseSensitive(gltf, "nodes");
    int n = cJSON_GetArraySize(nodes);
    int *parent = n > 0 ? malloc(sizeof(int) * (size_t)n) : NULL;
    bool any_node = false;
    if (parent) {
        for (int i = 0; i < n; i++) parent[i] = -1;
        for (int i = 0; i < n; i++) {
            const cJSON *ch;
            cJSON_ArrayForEach(ch, cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(nodes, i), "children"))
                if (cJSON_IsNumber(ch) && ch->valueint >= 0 && ch->valueint < n) parent[ch->valueint] = i;
        }
        for (int i = 0; i < n; i++) {
            const cJSON *node = cJSON_GetArrayItem(nodes, i);
            const cJSON *mesh = cJSON_GetObjectItemCaseSensitive(node, "mesh");
            if (!cJSON_IsNumber(mesh)) continue;
            any_node = true;
            BoundingBox mb = gltf_mesh_box(gltf, mesh->valueint);
            if (box_empty(mb)) continue;
            Matrix world = gltf_local(node);
            for (int p = parent[i], depth = 0; p >= 0 && depth < n; p = parent[p], depth++)
                world = MatrixMultiply(world, gltf_local(cJSON_GetArrayItem(nodes, p)));
            BoundingBox wb = box_transform(mb, world);
            box_add(&box, wb.min);
            box_add(&box, wb.max);
        }
        free(parent);
    }
    if (!any_node) {
        int meshes = cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(gltf, "meshes"));
        for (int i = 0; i < meshes; i++) {
            BoundingBox mb = gltf_mesh_box(gltf, i);
            if (!box_empty(mb)) { box_add(&box, mb.min); box_add(&box, mb.max); }
        }
    }
    cJSON_Delete(gltf);
    return box;
}

static uint32_t read_u32(const unsigned char *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static BoundingBox obj_bounds(const char *text) {
    BoundingBox box = EMPTY_BOX;
    for (const char *line = text; line && *line; line = strchr(line, '\n'), line = line ? line + 1 : NULL) {
        Vector3 v;
        if (line[0] == 'v' && (line[1] == ' ' || line[1] == '\t') &&
            sscanf(line + 2, "%f %f %f", &v.x, &v.y, &v.z) == 3)
            box_add(&box, v);
    }
    return box;
}

// Empty if the file cannot be read or its format is not one we can read without GL
static BoundingBox file_bounds(const char *full) {
    size_t len = 0;
    BoundingBox box = EMPTY_BOX;
    if (!IsFileExtension(full, ".gltf;.glb;.obj")) return box;
    char *data = read_file(full, &len);
    if (!data) return box;
    const unsigned char *u = (const unsigned char *)data;
    if (IsFileExtension(full, ".obj")) box = obj_bounds(data);
    else if (len >= 20 && memcmp(data, "glTF", 4) == 0) {           // .glb: header, then the JSON chunk
        uint32_t chunk = read_u32(u + 12);
        if (read_u32(u + 16) == 0x4E4F534Au && chunk <= len - 20) box = gltf_bounds(data + 20, chunk);
    } else box = gltf_bounds(data, len);
    free(data);
    return box;
}

// ---------- The cache ----------

typedef struct {
    char       *path;          // our own copy
    Model       model;         // valid when loaded
    bool        loaded;        // model is this path's own (else Get gives the placeholder)
    bool        warned;        // already logged as missing/bad
    BoundingBox bounds;        // local
    long        mtime;         // of the file when last loaded, 0 if it did not exist
} CacheEntry;

struct ModelCache {
    char        *root;
    bool         gpu;
    CacheEntry **slots;        // open addressing, linear probing; entries never move
    int          cap, count;   // cap is a power of two
    Model        placeholder;
    bool         has_placeholder;
};

static uint32_t hash_str(const char *s) {
    uint32_t h = 2166136261u;
    for (; *s; s++) h = (h ^ (unsigned char)*s) * 16777619u;
    return h;
}

static int find_slot(CacheEntry *const *slots, int cap, const char *path) {
    int i = (int)(hash_str(path) & (uint32_t)(cap - 1));
    while (slots[i] && strcmp(slots[i]->path, path) != 0) i = (i + 1) & (cap - 1);
    return i;
}

static void grow(ModelCache *c) {
    int cap = c->cap ? c->cap * 2 : 64;
    CacheEntry **slots = calloc((size_t)cap, sizeof *slots);
    if (!slots) return;
    for (int i = 0; i < c->cap; i++)
        if (c->slots[i]) slots[find_slot(slots, cap, c->slots[i]->path)] = c->slots[i];
    free(c->slots);
    c->slots = slots;
    c->cap = cap;
}

static void full_path(const ModelCache *c, const char *path, char *out, size_t size) {
    bool absolute = path[0] == '/' || path[0] == '\\' || (path[0] && path[1] == ':');
    if (absolute || !c->root[0]) snprintf(out, size, "%s", path);
    else snprintf(out, size, "%s/%s", c->root, path);
}

static BoundingBox model_bounds(Model m) {
    BoundingBox box = EMPTY_BOX;
    for (int i = 0; i < m.meshCount; i++) {
        if (!m.meshes[i].vertices || m.meshes[i].vertexCount <= 0) continue;
        BoundingBox mb = box_transform(GetMeshBoundingBox(m.meshes[i]), m.transform);
        box_add(&box, mb.min);
        box_add(&box, mb.max);
    }
    return box;
}

// (Re)loads an entry from its file
static void load_entry(ModelCache *c, CacheEntry *e) {
    char full[1024];
    full_path(c, e->path, full, sizeof full);
    if (e->loaded) { UnloadModel(e->model); e->loaded = false; }
    bool exists = FileExists(full);
    e->mtime = exists ? GetFileModTime(full) : 0;
    e->bounds = EMPTY_BOX;
    if (exists && c->gpu) {
        Model m = LoadModel(full);
        if (IsModelValid(m) && m.meshCount > 0) {
            e->model = m;
            e->loaded = true;
            e->bounds = model_bounds(m);
        } else if (m.meshCount > 0 || m.materialCount > 0) {
            UnloadModel(m);
        }
    } else if (exists) {
        e->bounds = file_bounds(full);
    }
    bool bad = !exists || (c->gpu && !e->loaded);
    if (bad && !e->warned) {
        Log_Error("ModelCache: %s '%s', using a 1 m cube", exists ? "cannot load" : "no such file", full);
        e->warned = true;
    }
    if (!bad) e->warned = false;
    if (box_empty(e->bounds)) e->bounds = UNIT_CUBE;       // missing, bad, or unknown without GL
}

static CacheEntry *entry_of(ModelCache *c, const char *path) {
    if (!c || !path || !path[0]) return NULL;
    if (c->cap) {
        CacheEntry *e = c->slots[find_slot(c->slots, c->cap, path)];
        if (e) return e;
    }
    if ((c->count + 1) * 4 > c->cap * 3) grow(c);       // at most 3/4 full
    if ((c->count + 1) * 4 > c->cap * 3) return NULL;   // out of memory
    CacheEntry *e = calloc(1, sizeof *e);
    if (!e || !(e->path = malloc(strlen(path) + 1))) { free(e); return NULL; }
    strcpy(e->path, path);
    load_entry(c, e);
    c->slots[find_slot(c->slots, c->cap, path)] = e;
    c->count++;
    return e;
}

ModelCache *ModelCache_Create(const char *root, bool gpu) {
    ModelCache *c = calloc(1, sizeof *c);
    if (!c) return NULL;
    if (!root) root = "";
    c->root = malloc(strlen(root) + 1);
    if (!c->root) { free(c); return NULL; }
    strcpy(c->root, root);
    size_t n = strlen(c->root);
    while (n > 1 && (c->root[n - 1] == '/' || c->root[n - 1] == '\\')) c->root[--n] = 0;
    c->gpu = gpu;
    return c;
}

void ModelCache_Destroy(ModelCache *c) {
    if (!c) return;
    for (int i = 0; i < c->cap; i++) {
        CacheEntry *e = c->slots[i];
        if (!e) continue;
        if (e->loaded) UnloadModel(e->model);
        free(e->path);
        free(e);
    }
    if (c->has_placeholder) UnloadModel(c->placeholder);
    free(c->slots);
    free(c->root);
    free(c);
}

const Model *ModelCache_Get(ModelCache *c, const char *path) {
    if (!c || !c->gpu) return NULL;
    CacheEntry *e = entry_of(c, path);
    if (!e) return NULL;
    if (e->loaded) return &e->model;
    if (!c->has_placeholder) {
        c->placeholder = LoadModelFromMesh(GenMeshCube(1, 1, 1));
        c->has_placeholder = true;
    }
    return &c->placeholder;
}

BoundingBox ModelCache_Bounds(ModelCache *c, const char *path) {
    CacheEntry *e = entry_of(c, path);
    return e ? e->bounds : UNIT_CUBE;
}

void ModelCache_ReloadChanged(ModelCache *c) {
    if (!c) return;
    char full[1024];
    for (int i = 0; i < c->cap; i++) {
        CacheEntry *e = c->slots[i];
        if (!e) continue;
        full_path(c, e->path, full, sizeof full);
        long mtime = FileExists(full) ? GetFileModTime(full) : 0;
        if (mtime != e->mtime) {
            if (mtime) Log_Info("ModelCache: reloading '%s'", e->path);
            load_entry(c, e);
        }
    }
}

int ModelCache_Count(const ModelCache *c) { return c ? c->count : 0; }

// ---------- Drawing ----------

void Scene_Draw(const World *w, ModelCache *c) {
    if (!c || !c->gpu) return;
    ComponentId ids[] = { World_FindComponent(w, "Model"), World_FindComponent(w, "WorldTransform") };
    if (ids[0] == COMPONENT_NONE || ids[1] == COMPONENT_NONE) return;
    for (Query q = World_Query((World *)w, ids, 2); Query_Next(&q);) {
        const CModel *m = q.data[0];
        const Model *model = ModelCache_Get(c, m->path);
        if (!model) continue;
        Model copy = *model;
        copy.transform = MatrixMultiply(model->transform, ((const CWorldTransform *)q.data[1])->matrix);
        DrawModel(copy, (Vector3){ 0, 0, 0 }, 1.0f, m->tint);
    }
}

// ---------- Bounds and picking ----------

static Matrix world_of(const World *w, Entity e, ComponentId wt_id) {
    const CWorldTransform *wt = World_GetRaw(w, e, wt_id);
    return wt ? wt->matrix : Scene_WorldMatrix(w, e);
}

static BoundingBox bounds_with(const World *w, ModelCache *c, Entity e, Matrix world, ComponentId model_id) {
    const CModel *m = World_GetRaw(w, e, model_id);
    if (!m) {
        Vector3 p = { world.m12, world.m13, world.m14 }, h = { 0.25f, 0.25f, 0.25f };
        return (BoundingBox){ Vector3Subtract(p, h), Vector3Add(p, h) };
    }
    return box_transform(ModelCache_Bounds(c, m->path), world);
}

BoundingBox Scene_EntityBounds(const World *w, ModelCache *c, Entity e) {
    Matrix world = world_of(w, e, World_FindComponent(w, "WorldTransform"));
    return bounds_with(w, c, e, world, World_FindComponent(w, "Model"));
}

// Slab test. Returns where the ray enters the box, or where it leaves if it starts
// inside; -1 if it misses. *enter gets the entry distance clamped to 0.
static float ray_box(Ray r, BoundingBox b, float *enter) {
    float tmin = -FLT_MAX, tmax = FLT_MAX;
    const float o[3] = { r.position.x, r.position.y, r.position.z };
    const float d[3] = { r.direction.x, r.direction.y, r.direction.z };
    const float lo[3] = { b.min.x, b.min.y, b.min.z }, hi[3] = { b.max.x, b.max.y, b.max.z };
    for (int i = 0; i < 3; i++) {
        if (fabsf(d[i]) < 1e-12f) {
            if (o[i] < lo[i] || o[i] > hi[i]) return -1;
            continue;
        }
        float t1 = (lo[i] - o[i]) / d[i], t2 = (hi[i] - o[i]) / d[i];
        if (t1 > t2) { float t = t1; t1 = t2; t2 = t; }
        if (t1 > tmin) tmin = t1;
        if (t2 < tmax) tmax = t2;
        if (tmin > tmax) return -1;
    }
    if (tmax < 0) return -1;
    *enter = tmin > 0 ? tmin : 0;
    return tmin >= 0 ? tmin : tmax;
}

Entity Scene_Pick(const World *w, ModelCache *c, Ray ray, float *out_dist) {
    Entity best = ENTITY_NULL;
    float best_t = FLT_MAX;
    ComponentId model_id = World_FindComponent(w, "Model");
    ComponentId ids[] = { World_FindComponent(w, "WorldTransform") };
    if (ids[0] != COMPONENT_NONE && Vector3LengthSqr(ray.direction) > 0) {
        ray.direction = Vector3Normalize(ray.direction);
        for (Query q = World_Query((World *)w, ids, 1); Query_Next(&q);) {
            Matrix world = ((const CWorldTransform *)q.data[0])->matrix;
            BoundingBox box = bounds_with(w, c, q.entity, world, model_id);
            float enter, t = ray_box(ray, box, &enter);
            if (t < 0 || enter >= best_t) continue;
            const CModel *m = World_GetRaw(w, q.entity, model_id);
            const Model *model = m ? ModelCache_Get(c, m->path) : NULL;
            if (model) {                                  // refine against the triangles
                Matrix mt = MatrixMultiply(model->transform, world);
                float mesh_t = FLT_MAX;
                bool have_triangles = false;
                for (int i = 0; i < model->meshCount; i++) {
                    if (!model->meshes[i].vertices) continue;
                    have_triangles = true;
                    RayCollision hit = GetRayCollisionMesh(ray, model->meshes[i], mt);
                    if (hit.hit && hit.distance >= 0 && hit.distance < mesh_t) mesh_t = hit.distance;
                }
                if (have_triangles) {
                    if (mesh_t == FLT_MAX) continue;      // through the box, past the model
                    t = mesh_t;
                }
            }
            if (t < best_t) { best_t = t; best = q.entity; }
        }
    }
    if (out_dist) *out_dist = best ? best_t : 0;
    return best;
}
