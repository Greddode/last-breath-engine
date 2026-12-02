#include "engine/animodel.h"
#include "engine/log.h"
#include "third_party/cjson/cJSON.h"
#include <math.h>
#include <raymath.h>
#include <rlgl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_MODELS  16          // different model files loaded at once
#define MAX_NODES   4096        // more nodes than this in one file: we don't touch its skeleton

// raylib 6 renamed the animation fields and samples clips at 60 frames a second (raylib 5.5:
// every 17 ms). These few names let the rest of the file work with either version.
#if RAYLIB_VERSION_MAJOR >= 6
    #define BONE_COUNT(model)  ((int)(model).skeleton.boneCount)
    #define BIND_POSE(model)   ((model).skeleton.bindPose)
    #define FRAMES(anim)       ((anim).keyframeCount)
    #define POSES(anim)        ((anim).keyframePoses)
    #define FRAME_TIME         (1.0f / 60.0f)
    typedef float FrameNumber;        // raylib 6 blends between frames: smoother
#else
    #define BONE_COUNT(model)  ((model).boneCount)
    #define BIND_POSE(model)   ((model).bindPose)
    #define FRAMES(anim)       ((anim).frameCount)
    #define POSES(anim)        ((anim).framePoses)
    #define FRAME_TIME         0.017f
    typedef int FrameNumber;
#endif

struct AnimModel {
    Model           model;
    ModelAnimation *clips;
    int             clip_count;
    Matrix          fix;        // the skeleton's parent transform, put back when drawing
    BoundingBox     bounds;     // rest pose, fix included
    bool            posed;      // the GPU holds an animated pose, not the rest pose
};

static struct { char path[256]; AnimModel *m; } cache[MAX_MODELS];
static int cache_count;

// ---------- Reading a glTF file ----------
// raylib reads the meshes and the clips for us, but how it turns the clips into bone poses
// has changed between versions, and for skeletons with a turned or scaled parent node (FBX
// exports) every version gets it wrong in its own way. So we read the skeleton and the clips
// from the file ourselves and write the poses into raylib's arrays. The format:
//   .glb:  "glTF" header (12 bytes), a JSON chunk, a BIN chunk (the numbers)
//   .gltf: JSON text, with the numbers in a separate .bin file next to it

typedef struct {
    unsigned char *file;        // the whole file (freed at the end)
    unsigned char *extra;       // a .gltf's separate .bin file, if any
    cJSON         *json;
    const unsigned char *bin;   // the numbers
    size_t         bin_len;
} Gltf;

static uint32_t U32(const unsigned char *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void GltfFree(Gltf *g) {
    if (g->json)  cJSON_Delete(g->json);
    if (g->file)  UnloadFileData(g->file);
    if (g->extra) UnloadFileData(g->extra);
    memset(g, 0, sizeof *g);
}

static bool GltfRead(const char *path, Gltf *g) {
    memset(g, 0, sizeof *g);
    int size = 0;
    g->file = LoadFileData(path, &size);
    if (!g->file) return false;
    if (size >= 20 && memcmp(g->file, "glTF", 4) == 0) {
        uint32_t len = U32(g->file + 12);
        if (memcmp(g->file + 16, "JSON", 4) != 0 || len > (uint32_t)size - 20) { GltfFree(g); return false; }
        g->json = cJSON_ParseWithLength((const char *)g->file + 20, len);
        size_t at = 20 + (size_t)len;                       // the BIN chunk follows
        if (at + 8 <= (size_t)size && memcmp(g->file + at + 4, "BIN", 3) == 0) {
            uint32_t blen = U32(g->file + at);
            if (blen <= (size_t)size - at - 8) { g->bin = g->file + at + 8; g->bin_len = blen; }
        }
    } else {
        g->json = cJSON_ParseWithLength((const char *)g->file, (size_t)size);
        const cJSON *buf = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(g->json, "buffers"), 0);
        const cJSON *uri = cJSON_GetObjectItemCaseSensitive(buf, "uri");
        if (cJSON_IsString(uri) && strncmp(uri->valuestring, "data:", 5) != 0) {
            int blen = 0;
            g->extra = LoadFileData(TextFormat("%s/%s", GetDirectoryPath(path), uri->valuestring), &blen);
            g->bin = g->extra;
            g->bin_len = (size_t)blen;
        }
    }
    if (!g->json) { GltfFree(g); return false; }
    return true;
}

static float Num(const cJSON *array, int i, float fallback) {
    const cJSON *v = cJSON_GetArrayItem(array, i);
    return cJSON_IsNumber(v) ? (float)v->valuedouble : fallback;
}

static int Int(const cJSON *obj, const char *key, int fallback) {
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(obj, key);
    return cJSON_IsNumber(v) ? v->valueint : fallback;
}

// An accessor: a run of float values in the BIN data (count items of 'width' floats each).
// False if it isn't plain floats or doesn't fit in the data.
typedef struct { const unsigned char *data; int count, width, stride; } Floats;

static bool Accessor(const Gltf *g, int index, Floats *out) {
    const cJSON *acc = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(g->json, "accessors"), index);
    if (!acc || !g->bin || Int(acc, "componentType", 0) != 5126) return false;   // 5126 = float
    const cJSON *type = cJSON_GetObjectItemCaseSensitive(acc, "type");
    if (!cJSON_IsString(type)) return false;
    int width = strcmp(type->valuestring, "SCALAR") == 0 ? 1 : strcmp(type->valuestring, "VEC3") == 0 ? 3
              : strcmp(type->valuestring, "VEC4") == 0 ? 4 : 0;
    const cJSON *view = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(g->json, "bufferViews"), Int(acc, "bufferView", -1));
    if (!width || !view || Int(view, "buffer", 0) != 0) return false;
    int count  = Int(acc, "count", 0);
    int stride = Int(view, "byteStride", 0);
    if (stride == 0) stride = width * 4;
    size_t start = (size_t)Int(view, "byteOffset", 0) + (size_t)Int(acc, "byteOffset", 0);
    if (count <= 0 || stride < width * 4 || start + (size_t)(count - 1) * stride + (size_t)width * 4 > g->bin_len) return false;
    *out = (Floats){ g->bin + start, count, width, stride };
    return true;
}

static float FloatAt(const Floats *f, int item, int k) {
    float v;
    memcpy(&v, f->data + (size_t)item * f->stride + (size_t)k * 4, 4);   // memcpy: the data may not be aligned
    return v;
}

// ---------- The skeleton ----------

typedef struct { Vector3 t; Quaternion r; Vector3 s; } Trs;

static Matrix TrsMatrix(Trs x) {      // scale, then turn, then move
    return MatrixMultiply(MatrixMultiply(MatrixScale(x.s.x, x.s.y, x.s.z), QuaternionToMatrix(x.r)),
                          MatrixTranslate(x.t.x, x.t.y, x.t.z));
}

// A node's own transform. glTF gives either translation/rotation/scale or a 4x4 matrix
// (stored column by column, the same order as raylib's m0..m15).
static Trs NodeTrs(const cJSON *node) {
    Trs x;
    const cJSON *mat = cJSON_GetObjectItemCaseSensitive(node, "matrix");
    if (cJSON_GetArraySize(mat) == 16) {
        Matrix m = { Num(mat, 0, 1), Num(mat, 4, 0), Num(mat, 8, 0),  Num(mat, 12, 0),
                     Num(mat, 1, 0), Num(mat, 5, 1), Num(mat, 9, 0),  Num(mat, 13, 0),
                     Num(mat, 2, 0), Num(mat, 6, 0), Num(mat, 10, 1), Num(mat, 14, 0),
                     Num(mat, 3, 0), Num(mat, 7, 0), Num(mat, 11, 0), Num(mat, 15, 1) };
        MatrixDecompose(m, &x.t, &x.r, &x.s);
        return x;
    }
    const cJSON *t = cJSON_GetObjectItemCaseSensitive(node, "translation");
    const cJSON *r = cJSON_GetObjectItemCaseSensitive(node, "rotation");
    const cJSON *s = cJSON_GetObjectItemCaseSensitive(node, "scale");
    x.t = (Vector3){ Num(t, 0, 0), Num(t, 1, 0), Num(t, 2, 0) };
    x.r = (Quaternion){ Num(r, 0, 0), Num(r, 1, 0), Num(r, 2, 0), Num(r, 3, 1) };
    x.s = (Vector3){ Num(s, 0, 1), Num(s, 1, 1), Num(s, 2, 1) };
    return x;
}

typedef struct {
    int     bones;
    int    *node;          // bone -> its node in the file
    int    *parent;        // bone -> parent bone, -1 for a root bone
    Trs    *rest;          // bone -> its own rest transform (relative to its parent)
    Matrix  above;         // the world transform of whatever holds the skeleton
} Skeleton;

static void SkeletonFree(Skeleton *k) { free(k->node); free(k->parent); free(k->rest); memset(k, 0, sizeof *k); }

static bool SkeletonRead(const Gltf *g, Skeleton *k) {
    memset(k, 0, sizeof *k);
    const cJSON *nodes  = cJSON_GetObjectItemCaseSensitive(g->json, "nodes");
    const cJSON *skin   = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(g->json, "skins"), 0);
    const cJSON *joints = cJSON_GetObjectItemCaseSensitive(skin, "joints");
    int n = cJSON_GetArraySize(nodes), b = cJSON_GetArraySize(joints);
    if (n <= 0 || n > MAX_NODES || b <= 0 || b > n) return false;

    int *node_parent = malloc(sizeof(int) * (size_t)n);     // node -> parent node
    int *bone_of     = malloc(sizeof(int) * (size_t)n);     // node -> bone, -1 if not a bone
    k->node   = malloc(sizeof(int) * (size_t)b);
    k->parent = malloc(sizeof(int) * (size_t)b);
    k->rest   = malloc(sizeof(Trs) * (size_t)b);
    k->bones  = b;
    bool ok = node_parent && bone_of && k->node && k->parent && k->rest;
    if (ok) {
        for (int i = 0; i < n; i++) { node_parent[i] = -1; bone_of[i] = -1; }
        for (int i = 0; i < n; i++) {
            const cJSON *c;
            cJSON_ArrayForEach(c, cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(nodes, i), "children"))
                if (cJSON_IsNumber(c) && c->valueint >= 0 && c->valueint < n) node_parent[c->valueint] = i;
        }
        for (int j = 0; j < b && ok; j++) {
            const cJSON *v = cJSON_GetArrayItem(joints, j);
            ok = cJSON_IsNumber(v) && v->valueint >= 0 && v->valueint < n;
            if (ok) { k->node[j] = v->valueint; bone_of[v->valueint] = j; }
        }
    }
    int root = -1;
    for (int j = 0; ok && j < b; j++) {
        int p = node_parent[k->node[j]];
        k->parent[j] = p >= 0 ? bone_of[p] : -1;
        k->rest[j] = NodeTrs(cJSON_GetArrayItem(nodes, k->node[j]));
        if (k->parent[j] < 0) {
            if (root >= 0 && node_parent[k->node[root]] != p) ok = false;   // two skeletons in different places: no
            root = j;
        }
    }
    if (ok && root >= 0) {                                  // everything above the root bone, child first
        k->above = MatrixIdentity();
        int steps = 0;
        for (int i = node_parent[k->node[root]]; i >= 0 && steps++ < n; i = node_parent[i])
            k->above = MatrixMultiply(k->above, TrsMatrix(NodeTrs(cJSON_GetArrayItem(nodes, i))));
    }
    // raylib needs parents before children in its bone list (glTF files nearly always are)
    for (int j = 0; ok && j < b; j++) if (k->parent[j] >= j) ok = false;
    free(node_parent);
    free(bone_of);
    if (!ok || root < 0) { SkeletonFree(k); return false; }
    return true;
}

// Each bone's pose in the skeleton's own space (raylib's format), from each bone's own
// transform: a bone is its own transform, then its parent's, then the parent's parent's...
static void SkeletonPose(const Skeleton *k, const Trs *local, Transform *out, Matrix *scratch) {
    for (int j = 0; j < k->bones; j++) {
        Matrix m = TrsMatrix(local[j]);
        if (k->parent[j] >= 0) m = MatrixMultiply(m, scratch[k->parent[j]]);
        scratch[j] = m;
        MatrixDecompose(m, &out[j].translation, &out[j].rotation, &out[j].scale);
    }
}

// The value of one animation channel at time t (seconds)
static void Sample(const Floats *times, const Floats *values, bool step, bool cubic, float t, float *out) {
    int n = times->count, w = values->width;
    int lo = 0;
    while (lo + 1 < n && FloatAt(times, lo + 1, 0) <= t) lo++;
    int hi = lo + 1 < n ? lo + 1 : lo;
    float t0 = FloatAt(times, lo, 0), t1 = FloatAt(times, hi, 0);
    float f = (hi != lo && t1 > t0 && !step) ? Clamp((t - t0) / (t1 - t0), 0.0f, 1.0f) : 0.0f;
    if (t <= t0) f = 0.0f;
    int a = cubic ? 3 * lo + 1 : lo, c = cubic ? 3 * hi + 1 : hi;   // cubic: [in, value, out] per key
    for (int i = 0; i < w; i++) out[i] = FloatAt(values, a, i) * (1.0f - f) + FloatAt(values, c, i) * f;
    if (w == 4) {                                           // rotations: the short way round, renormalised
        Quaternion q0 = { FloatAt(values, a, 0), FloatAt(values, a, 1), FloatAt(values, a, 2), FloatAt(values, a, 3) };
        Quaternion q1 = { FloatAt(values, c, 0), FloatAt(values, c, 1), FloatAt(values, c, 2), FloatAt(values, c, 3) };
        Quaternion q = QuaternionSlerp(q0, q1, f);
        out[0] = q.x; out[1] = q.y; out[2] = q.z; out[3] = q.w;
    }
}

// Rewrite one clip's poses from the file. raylib already decided the clip's frame count (its
// length at its own frame rate); we fill those same frames.
static void RebuildClip(const Gltf *g, const Skeleton *k, int index, ModelAnimation *anim, Trs *local, Matrix *scratch) {
    const cJSON *a = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(g->json, "animations"), index);
    const cJSON *samplers = cJSON_GetObjectItemCaseSensitive(a, "samplers");
    const cJSON *channels = cJSON_GetObjectItemCaseSensitive(a, "channels");
    if (!a || (int)anim->boneCount != k->bones) return;

    for (int f = 0; f < FRAMES(*anim); f++) {
        float t = f * FRAME_TIME;
        memcpy(local, k->rest, sizeof(Trs) * (size_t)k->bones);   // bones without a channel stay at rest
        const cJSON *ch;
        cJSON_ArrayForEach(ch, channels) {
            const cJSON *target = cJSON_GetObjectItemCaseSensitive(ch, "target");
            const cJSON *path   = cJSON_GetObjectItemCaseSensitive(target, "path");
            const cJSON *smp    = cJSON_GetArrayItem(samplers, Int(ch, "sampler", -1));
            int node = Int(target, "node", -1), bone = -1;
            for (int j = 0; j < k->bones; j++) if (k->node[j] == node) { bone = j; break; }
            if (bone < 0 || !smp || !cJSON_IsString(path)) continue;
            Floats times, values;
            if (!Accessor(g, Int(smp, "input", -1), &times) || !Accessor(g, Int(smp, "output", -1), &values)) continue;
            const cJSON *interp = cJSON_GetObjectItemCaseSensitive(smp, "interpolation");
            bool step  = cJSON_IsString(interp) && strcmp(interp->valuestring, "STEP") == 0;
            bool cubic = cJSON_IsString(interp) && strcmp(interp->valuestring, "CUBICSPLINE") == 0;
            if (values.count < times.count * (cubic ? 3 : 1)) continue;
            float v[4];
            if (strcmp(path->valuestring, "translation") == 0 && values.width == 3) {
                Sample(&times, &values, step, cubic, t, v);
                local[bone].t = (Vector3){ v[0], v[1], v[2] };
            } else if (strcmp(path->valuestring, "rotation") == 0 && values.width == 4) {
                Sample(&times, &values, step, cubic, t, v);
                local[bone].r = QuaternionNormalize((Quaternion){ v[0], v[1], v[2], v[3] });
            } else if (strcmp(path->valuestring, "scale") == 0 && values.width == 3) {
                Sample(&times, &values, step, cubic, t, v);
                local[bone].s = (Vector3){ v[0], v[1], v[2] };
            }
        }
        SkeletonPose(k, local, POSES(*anim)[f], scratch);
    }
}

// ---------- Repairs ----------

static bool NearlyIdentity(Matrix m) {
    float a[16] = { m.m0, m.m1, m.m2, m.m3, m.m4, m.m5, m.m6, m.m7, m.m8, m.m9, m.m10, m.m11, m.m12, m.m13, m.m14, m.m15 };
    for (int i = 0; i < 16; i++) if (fabsf(a[i] - ((i % 5 == 0) ? 1.0f : 0.0f)) > 1e-5f) return false;
    return true;
}

// raylib loads the mesh in world space: the skeleton's parent (often a 100x scale and a
// -90 degree turn) is baked into it. Our poses are in the skeleton's own space, so move the
// mesh there too (undo the parent); AnimModel_Draw puts the parent back.
static void MoveMesh(Model *model, Matrix inv) {
    Matrix turn = inv;                                          // for normals: no translation
    turn.m12 = turn.m13 = turn.m14 = 0.0f;
    for (int k = 0; k < model->meshCount; k++) {
        Mesh *mesh = &model->meshes[k];
        for (int i = 0; i < mesh->vertexCount; i++) {
            Vector3 p = Vector3Transform((Vector3){ mesh->vertices[3*i], mesh->vertices[3*i+1], mesh->vertices[3*i+2] }, inv);
            mesh->vertices[3*i] = p.x; mesh->vertices[3*i+1] = p.y; mesh->vertices[3*i+2] = p.z;
            if (mesh->animVertices) { mesh->animVertices[3*i] = p.x; mesh->animVertices[3*i+1] = p.y; mesh->animVertices[3*i+2] = p.z; }
            if (!mesh->normals) continue;
            Vector3 nrm = Vector3Normalize(Vector3Transform((Vector3){ mesh->normals[3*i], mesh->normals[3*i+1], mesh->normals[3*i+2] }, turn));
            mesh->normals[3*i] = nrm.x; mesh->normals[3*i+1] = nrm.y; mesh->normals[3*i+2] = nrm.z;
            if (mesh->animNormals) { mesh->animNormals[3*i] = nrm.x; mesh->animNormals[3*i+1] = nrm.y; mesh->animNormals[3*i+2] = nrm.z; }
        }
        rlUpdateVertexBuffer(mesh->vboId[0], mesh->vertices, mesh->vertexCount * 3 * (int)sizeof(float), 0);
        if (mesh->normals) rlUpdateVertexBuffer(mesh->vboId[2], mesh->normals, mesh->vertexCount * 3 * (int)sizeof(float), 0);
    }
}

// The whole skeleton repair: read the file, rebuild the rest pose and every clip in the
// skeleton's own space, move the mesh to match. False (and the model untouched) if the file
// has something we don't handle; raylib's own poses are used then.
static bool RebuildSkeleton(AnimModel *m, const char *path) {
    Gltf g;
    if (!GltfRead(path, &g)) return false;
    Skeleton k;
    bool ok = SkeletonRead(&g, &k) && k.bones == BONE_COUNT(m->model);
    if (ok) {
        Trs    *local   = malloc(sizeof(Trs) * (size_t)k.bones);
        Matrix *scratch = malloc(sizeof(Matrix) * (size_t)k.bones);
        if (local && scratch) {
            SkeletonPose(&k, k.rest, BIND_POSE(m->model), scratch);
            for (int c = 0; c < m->clip_count; c++) RebuildClip(&g, &k, c, &m->clips[c], local, scratch);
            m->fix = k.above;
            if (!NearlyIdentity(k.above)) MoveMesh(&m->model, MatrixInvert(k.above));
        } else {
            ok = false;
        }
        free(local);
        free(scratch);
        SkeletonFree(&k);
    }
    GltfFree(&g);
    return ok;
}

// glTF stores material colours linear; raylib draws them as if they were screen colours,
// which makes every model too dark. Convert once at load.
static unsigned char ToScreen(unsigned char c) {
    return (unsigned char)(255.0f * powf(c / 255.0f, 1.0f / 2.2f) + 0.5f);
}

static BoundingBox RestBounds(const Model *model, Matrix fix) {
    BoundingBox b = { { 1e9f, 1e9f, 1e9f }, { -1e9f, -1e9f, -1e9f } };
    for (int k = 0; k < model->meshCount; k++) {
        const Mesh *mesh = &model->meshes[k];
        for (int i = 0; i < mesh->vertexCount; i++) {
            Vector3 p = Vector3Transform((Vector3){ mesh->vertices[3*i], mesh->vertices[3*i+1], mesh->vertices[3*i+2] }, fix);
            b.min = Vector3Min(b.min, p);
            b.max = Vector3Max(b.max, p);
        }
    }
    return b;
}

// ---------- Loading ----------

AnimModel *AnimModel_Load(const char *path) {
    for (int i = 0; i < cache_count; i++)
        if (strcmp(cache[i].path, path) == 0) return cache[i].m;
    if (cache_count >= MAX_MODELS)        { Log_Error("Too many models (%d)", MAX_MODELS); return NULL; }
    if (strlen(path) >= sizeof cache[0].path) { Log_Error("Model path too long: %s", path); return NULL; }
    if (!IsFileExtension(path, ".glb;.gltf")) { Log_Error("%s: only .glb and .gltf models are supported", path); return NULL; }
    if (!FileExists(path))                { Log_Error("Model not found: %s", path); return NULL; }

    AnimModel *m = calloc(1, sizeof *m);
    if (!m) return NULL;
    m->model = LoadModel(path);
    if (m->model.meshCount == 0) { Log_Error("Could not load model %s", path); free(m); return NULL; }
    m->clips = LoadModelAnimations(path, &m->clip_count);
    if (!m->clips) m->clip_count = 0;

    m->fix = MatrixIdentity();
    if (BONE_COUNT(m->model) > 0 && !RebuildSkeleton(m, path))
        Log_Error("%s: could not read its skeleton; animations may look wrong", GetFileName(path));
    for (int i = 0; i < m->model.materialCount; i++) {
        Color *c = &m->model.materials[i].maps[MATERIAL_MAP_DIFFUSE].color;
        c->r = ToScreen(c->r); c->g = ToScreen(c->g); c->b = ToScreen(c->b);
    }
    m->bounds = RestBounds(&m->model, m->fix);

    snprintf(cache[cache_count].path, sizeof cache[0].path, "%s", path);
    cache[cache_count].m = m;
    cache_count++;
    Log_Info("Model %s: %d meshes, %d bones, %d clips", GetFileName(path), m->model.meshCount, BONE_COUNT(m->model), m->clip_count);
    return m;
}

void AnimModel_UnloadAll(void) {
    for (int i = 0; i < cache_count; i++) {
        AnimModel *m = cache[i].m;
        if (m->clips) UnloadModelAnimations(m->clips, m->clip_count);
        UnloadModel(m->model);
        free(m);
    }
    cache_count = 0;
}

// ---------- Clips ----------

int AnimModel_ClipCount(const AnimModel *m) { return m ? m->clip_count : 0; }

int AnimModel_FindClip(const AnimModel *m, const char *name) {
    if (!m || !name) return -1;
    for (int i = 0; i < m->clip_count; i++)
        if (strcmp(m->clips[i].name, name) == 0) return i;
    return -1;
}

float AnimModel_ClipLength(const AnimModel *m, int clip) {
    if (!m || clip < 0 || clip >= m->clip_count || FRAMES(m->clips[clip]) < 1) return 0.0f;
    return (FRAMES(m->clips[clip]) - 1) * FRAME_TIME;
}

const char *AnimModel_ClipName(const AnimModel *m, int clip) {
    if (!m || clip < 0 || clip >= m->clip_count) return "";
    return m->clips[clip].name;
}

BoundingBox AnimModel_Bounds(const AnimModel *m) {
    BoundingBox none = { { 0, 0, 0 }, { 0, 0, 0 } };
    return m ? m->bounds : none;
}

// ---------- Drawing ----------

// Back to the rest pose on the GPU (only needed after an animated draw)
static void RestPose(AnimModel *m) {
    for (int k = 0; k < m->model.meshCount; k++) {
        Mesh *mesh = &m->model.meshes[k];
        rlUpdateVertexBuffer(mesh->vboId[0], mesh->vertices, mesh->vertexCount * 3 * (int)sizeof(float), 0);
        if (mesh->normals) rlUpdateVertexBuffer(mesh->vboId[2], mesh->normals, mesh->vertexCount * 3 * (int)sizeof(float), 0);
    }
#if RAYLIB_VERSION_MAJOR >= 6
    if (m->model.boneMatrices)                                  // raylib 6 keeps the bones' pose too
        for (int b = 0; b < BONE_COUNT(m->model); b++) m->model.boneMatrices[b] = MatrixIdentity();
#endif
    m->posed = false;
}

void AnimModel_Draw(AnimModel *m, int clip, float time, bool loop, Matrix transform, Color tint) {
    if (!m) return;
    if (clip >= 0 && clip < m->clip_count && FRAMES(m->clips[clip]) > 0) {
        const ModelAnimation *a = &m->clips[clip];
        int last = FRAMES(*a) - 1;                              // a looping clip's last frame is its first again
        float at = time > 0.0f ? time / FRAME_TIME : 0.0f;
        if (loop) at = last > 0 ? fmodf(at, (float)last) : 0.0f;
        else if (at > (float)last) at = (float)last;
        // Every drawer shares one mesh, so the pose is worked out again for each one, just
        // before it is drawn (on the CPU: raylib's default shader has no skinning)
        UpdateModelAnimation(m->model, *a, (FrameNumber)at);
        m->posed = true;
    } else if (m->posed) {
        RestPose(m);
    }
    m->model.transform = MatrixMultiply(m->fix, transform);    // the skeleton's parent first, then the world
    DrawModel(m->model, (Vector3){ 0.0f, 0.0f, 0.0f }, 1.0f, tint);
}