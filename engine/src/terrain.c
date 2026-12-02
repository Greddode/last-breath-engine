#include "engine/terrain.h"
#include "engine/bytes.h"
#include "engine/log.h"
#include "engine/noise.h"
#include "cJSON.h"
#include <raymath.h>
#include <rlgl.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LODS          4                       // steps of 1, 2, 4, 8 samples
#define FILE_VERSION  1

typedef struct {
    Mesh  mesh[LODS];
    bool  built;              // the meshes match the heights
    float min_y, max_y;       // height range of the tile (for picking its LOD)
} Tile;

struct Terrain {
    int      cells, n;        // n = samples per side = cells + 1
    float    spacing;
    float   *h;               // n * n heights
    Color   *splat;           // n * n layer weights
    float    min_h, max_h;    // never shrinks while editing: a safe box for raycasts

    int      tiles;           // tiles per side
    Tile    *tile;

    Texture2D layer_tex[TERRAIN_LAYERS];
    Color     layer_tint[TERRAIN_LAYERS];
    float     layer_tiling[TERRAIN_LAYERS];

    // Editing: the state before BeginEdit, and the samples touched since
    bool     editing;
    float   *before_h;
    Color   *before_s;
    int      tx0, tz0, tx1, tz1;        // touched rectangle (inclusive), tx0 > tx1 = none
};

struct TerrainUndo {
    int    x0, z0, w, d;                 // rectangle of samples
    float *before_h, *after_h;
    Color *before_s, *after_s;
};

// ---------- Shared drawing state ----------

static Shader   shader;
static bool     shader_ready;
static int      loc_tint, loc_tiling, loc_sun_dir, loc_sun, loc_ambient, loc_view, loc_fog, loc_fog_density;
static Texture2D white;
static Vector3  sun_dir   = { -0.4f, -1.0f, -0.3f };
static Vector3  sun_col   = { 1.0f, 0.95f, 0.85f };
static Vector3  amb_col   = { 0.35f, 0.40f, 0.48f };
static Vector3  fog_col   = { 0.62f, 0.72f, 0.82f };
static float    fog_density = 0.0f;
static bool     wireframe;
static int      tiles_drawn;

static const char *VS =
    "#version 330\n"
    "in vec3 vertexPosition; in vec2 vertexTexCoord; in vec3 vertexNormal; in vec4 vertexColor;\n"
    "uniform mat4 mvp;\n"
    "out vec2 uv; out vec3 normal; out vec4 splat; out vec3 world;\n"
    "void main() {\n"
    "    uv = vertexTexCoord; normal = vertexNormal; splat = vertexColor; world = vertexPosition;\n"
    "    gl_Position = mvp * vec4(vertexPosition, 1.0);\n"
    "}\n";

static const char *FS =
    "#version 330\n"
    "in vec2 uv; in vec3 normal; in vec4 splat; in vec3 world;\n"
    "uniform sampler2D texture0; uniform sampler2D texture1;\n"
    "uniform sampler2D texture2; uniform sampler2D texture3;\n"
    "uniform vec4 layerTint[4]; uniform vec4 layerTiling;\n"
    "uniform vec3 sunDir; uniform vec3 sunColor; uniform vec3 ambient;\n"
    "uniform vec3 viewPos; uniform vec3 fogColor; uniform float fogDensity;\n"
    "out vec4 finalColor;\n"
    "void main() {\n"
    "    vec4 w = splat; float s = w.r + w.g + w.b + w.a;\n"
    "    w = s > 0.0 ? w / s : vec4(1.0, 0.0, 0.0, 0.0);\n"
    "    vec3 c = texture(texture0, uv * layerTiling.x).rgb * layerTint[0].rgb * w.r\n"
    "           + texture(texture1, uv * layerTiling.y).rgb * layerTint[1].rgb * w.g\n"
    "           + texture(texture2, uv * layerTiling.z).rgb * layerTint[2].rgb * w.b\n"
    "           + texture(texture3, uv * layerTiling.w).rgb * layerTint[3].rgb * w.a;\n"
    "    vec3 n = normalize(normal);\n"
    "    float d = max(dot(n, -normalize(sunDir)), 0.0);\n"
    "    vec3 lit = c * (ambient + sunColor * d);\n"
    "    float f = 1.0 - exp(-fogDensity * length(viewPos - world));\n"
    "    finalColor = vec4(mix(lit, fogColor, clamp(f, 0.0, 1.0)), 1.0);\n"
    "}\n";

static void shader_init(void) {
    if (shader_ready) return;
    shader = LoadShaderFromMemory(VS, FS);
    shader.locs[SHADER_LOC_MAP_DIFFUSE]   = GetShaderLocation(shader, "texture0");
    shader.locs[SHADER_LOC_MAP_SPECULAR]  = GetShaderLocation(shader, "texture1");
    shader.locs[SHADER_LOC_MAP_NORMAL]    = GetShaderLocation(shader, "texture2");
    shader.locs[SHADER_LOC_MAP_ROUGHNESS] = GetShaderLocation(shader, "texture3");
    loc_tint        = GetShaderLocation(shader, "layerTint");
    loc_tiling      = GetShaderLocation(shader, "layerTiling");
    loc_sun_dir     = GetShaderLocation(shader, "sunDir");
    loc_sun         = GetShaderLocation(shader, "sunColor");
    loc_ambient     = GetShaderLocation(shader, "ambient");
    loc_view        = GetShaderLocation(shader, "viewPos");
    loc_fog         = GetShaderLocation(shader, "fogColor");
    loc_fog_density = GetShaderLocation(shader, "fogDensity");

    Image img = GenImageColor(1, 1, WHITE);
    white = LoadTextureFromImage(img);
    UnloadImage(img);
    shader_ready = true;
}

void Terrain_UnloadShared(void) {
    if (!shader_ready) return;
    UnloadShader(shader);
    UnloadTexture(white);
    shader_ready = false;
}

static Vector3 color3(Color c) { return (Vector3){ c.r / 255.0f, c.g / 255.0f, c.b / 255.0f }; }

void Terrain_SetLighting(Vector3 dir, Color sun, Color ambient) {
    sun_dir = dir; sun_col = color3(sun); amb_col = color3(ambient);
}

void Terrain_SetFog(Color color, float density) {
    fog_col = color3(color);
    fog_density = density < 0 ? 0 : density;
}

void Terrain_SetWireframe(bool on) { wireframe = on; }
int  Terrain_TilesDrawn(void) { return tiles_drawn; }

// ---------- Life ----------

static const Color default_tint[TERRAIN_LAYERS] = {
    { 96, 140, 70, 255 },     // grass
    { 120, 96, 70, 255 },     // dirt
    { 128, 128, 124, 255 },   // rock
    { 200, 186, 140, 255 },   // sand
};

static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

Terrain *Terrain_Create(int cells, float spacing) {
    cells = clampi(cells, TERRAIN_MIN_CELLS, TERRAIN_MAX_CELLS);
    cells = (cells + TERRAIN_TILE - 1) / TERRAIN_TILE * TERRAIN_TILE;
    if (!(spacing > 0.05f)) spacing = 1.0f;

    Terrain *t = calloc(1, sizeof *t);
    if (!t) return NULL;
    t->cells = cells;
    t->n = cells + 1;
    t->spacing = spacing;
    t->tiles = cells / TERRAIN_TILE;
    size_t count = (size_t)t->n * t->n;
    t->h     = calloc(count, sizeof *t->h);
    t->splat = malloc(count * sizeof *t->splat);
    t->tile  = calloc((size_t)t->tiles * t->tiles, sizeof *t->tile);
    if (!t->h || !t->splat || !t->tile) { Terrain_Free(t); return NULL; }
    for (size_t i = 0; i < count; i++) t->splat[i] = (Color){ 255, 0, 0, 0 };
    for (int i = 0; i < TERRAIN_LAYERS; i++) {
        t->layer_tint[i] = default_tint[i];
        t->layer_tiling[i] = 0.25f;
    }
    t->tx0 = 1; t->tx1 = 0;
    return t;
}

static void tile_unload(Tile *tl) {
    for (int l = 0; l < LODS; l++) {
        if (tl->mesh[l].vaoId || tl->mesh[l].vertices) UnloadMesh(tl->mesh[l]);
        memset(&tl->mesh[l], 0, sizeof tl->mesh[l]);
    }
    tl->built = false;
}

void Terrain_Free(Terrain *t) {
    if (!t) return;
    if (t->tile) for (int i = 0; i < t->tiles * t->tiles; i++) tile_unload(&t->tile[i]);
    free(t->tile);
    free(t->h);
    free(t->splat);
    free(t->before_h);
    free(t->before_s);
    free(t);
}

Terrain *Terrain_Clone(const Terrain *t) {
    Terrain *c = Terrain_Create(t->cells, t->spacing);
    if (!c) return NULL;
    size_t count = (size_t)t->n * t->n;
    memcpy(c->h, t->h, count * sizeof *t->h);
    memcpy(c->splat, t->splat, count * sizeof *t->splat);
    memcpy(c->layer_tex, t->layer_tex, sizeof c->layer_tex);
    memcpy(c->layer_tint, t->layer_tint, sizeof c->layer_tint);
    memcpy(c->layer_tiling, t->layer_tiling, sizeof c->layer_tiling);
    c->min_h = t->min_h;
    c->max_h = t->max_h;
    return c;
}

int     Terrain_Cells(const Terrain *t)   { return t->cells; }
float   Terrain_Spacing(const Terrain *t) { return t->spacing; }
float   Terrain_Size(const Terrain *t)    { return t->cells * t->spacing; }

Vector3 Terrain_Center(const Terrain *t) {
    float c = Terrain_Size(t) * 0.5f;
    return (Vector3){ c, Terrain_HeightAt(t, c, c), c };
}

// ---------- Samples ----------

static inline float H(const Terrain *t, int ix, int iz) {
    ix = clampi(ix, 0, t->cells); iz = clampi(iz, 0, t->cells);
    return t->h[iz * t->n + ix];
}

static void touch(Terrain *t, int ix, int iz) {
    if (t->tx0 > t->tx1) { t->tx0 = t->tx1 = ix; t->tz0 = t->tz1 = iz; return; }
    if (ix < t->tx0) t->tx0 = ix;
    if (ix > t->tx1) t->tx1 = ix;
    if (iz < t->tz0) t->tz0 = iz;
    if (iz > t->tz1) t->tz1 = iz;
}

// Tiles whose meshes use samples in [x0..x1] x [z0..z1] (normals reach one sample further)
static void dirty_rect(Terrain *t, int x0, int z0, int x1, int z1) {
    int a = clampi((x0 - 1) / TERRAIN_TILE, 0, t->tiles - 1), b = clampi((x1 + 1) / TERRAIN_TILE, 0, t->tiles - 1);
    int c = clampi((z0 - 1) / TERRAIN_TILE, 0, t->tiles - 1), d = clampi((z1 + 1) / TERRAIN_TILE, 0, t->tiles - 1);
    for (int tz = c; tz <= d; tz++)
        for (int tx = a; tx <= b; tx++) t->tile[tz * t->tiles + tx].built = false;
}

float Terrain_GetSample(const Terrain *t, int ix, int iz) {
    if (ix < 0 || iz < 0 || ix > t->cells || iz > t->cells) return 0.0f;
    return t->h[iz * t->n + ix];
}

static void set_h(Terrain *t, int ix, int iz, float h) {
    if (!isfinite(h)) return;
    t->h[iz * t->n + ix] = h;
    if (h < t->min_h) t->min_h = h;
    if (h > t->max_h) t->max_h = h;
    touch(t, ix, iz);
}

void Terrain_SetSample(Terrain *t, int ix, int iz, float h) {
    if (ix < 0 || iz < 0 || ix > t->cells || iz > t->cells) return;
    set_h(t, ix, iz, h);
    dirty_rect(t, ix, iz, ix, iz);
}

Color Terrain_GetSplat(const Terrain *t, int ix, int iz) {
    if (ix < 0 || iz < 0 || ix > t->cells || iz > t->cells) return (Color){ 255, 0, 0, 0 };
    return t->splat[iz * t->n + ix];
}

// Scale four weights so they add up to exactly 255
static Color normalize_splat(float w[4]) {
    float s = w[0] + w[1] + w[2] + w[3];
    if (s <= 0.0f) return (Color){ 255, 0, 0, 0 };
    int v[4], total = 0, big = 0;
    for (int i = 0; i < 4; i++) {
        v[i] = (int)(w[i] / s * 255.0f + 0.5f);
        total += v[i];
        if (w[i] > w[big]) big = i;
    }
    v[big] = clampi(v[big] + (255 - total), 0, 255);     // rounding leftovers go to the strongest
    return (Color){ (unsigned char)v[0], (unsigned char)v[1], (unsigned char)v[2], (unsigned char)v[3] };
}

void Terrain_SetSplat(Terrain *t, int ix, int iz, Color c) {
    if (ix < 0 || iz < 0 || ix > t->cells || iz > t->cells) return;
    float w[4] = { c.r, c.g, c.b, c.a };
    t->splat[iz * t->n + ix] = normalize_splat(w);
    touch(t, ix, iz);
    dirty_rect(t, ix, iz, ix, iz);
}

void Terrain_ImportHeights(Terrain *t, Image img, float min_h, float max_h) {
    if (!img.data || img.width < 2 || img.height < 2) return;
    Image g = ImageCopy(img);
    ImageFormat(&g, PIXELFORMAT_UNCOMPRESSED_GRAYSCALE);
    const unsigned char *p = g.data;
    for (int iz = 0; iz <= t->cells; iz++) {
        for (int ix = 0; ix <= t->cells; ix++) {
            float u = (float)ix / t->cells * (g.width - 1), v = (float)iz / t->cells * (g.height - 1);
            int x0 = (int)u, z0 = (int)v;
            int x1 = x0 + 1 < g.width ? x0 + 1 : x0, z1 = z0 + 1 < g.height ? z0 + 1 : z0;
            float fx = u - x0, fz = v - z0;
            float a = p[z0 * g.width + x0], b = p[z0 * g.width + x1];
            float c = p[z1 * g.width + x0], d = p[z1 * g.width + x1];
            float k = ((a * (1 - fx) + b * fx) * (1 - fz) + (c * (1 - fx) + d * fx) * fz) / 255.0f;
            set_h(t, ix, iz, min_h + k * (max_h - min_h));
        }
    }
    UnloadImage(g);
    dirty_rect(t, 0, 0, t->cells, t->cells);
}

// ---------- Asking about the ground ----------

bool Terrain_Contains(const Terrain *t, float x, float z) {
    float s = Terrain_Size(t);
    return x >= 0 && z >= 0 && x <= s && z <= s;
}

float Terrain_HeightAt(const Terrain *t, float x, float z) {
    float gx = Clamp(x / t->spacing, 0.0f, (float)t->cells);
    float gz = Clamp(z / t->spacing, 0.0f, (float)t->cells);
    int ix = (int)gx, iz = (int)gz;
    if (ix >= t->cells) ix = t->cells - 1;
    if (iz >= t->cells) iz = t->cells - 1;
    float fx = gx - ix, fz = gz - iz;
    float a = H(t, ix, iz), b = H(t, ix + 1, iz), c = H(t, ix, iz + 1), d = H(t, ix + 1, iz + 1);
    // The same two triangles the mesh is made of, so feet sit exactly on what is drawn
    if (fx + fz <= 1.0f) return a + (b - a) * fx + (c - a) * fz;
    return d + (c - d) * (1.0f - fx) + (b - d) * (1.0f - fz);
}

static Vector3 sample_normal(const Terrain *t, int ix, int iz) {
    float dx = H(t, ix - 1, iz) - H(t, ix + 1, iz);
    float dz = H(t, ix, iz - 1) - H(t, ix, iz + 1);
    return Vector3Normalize((Vector3){ dx, 2.0f * t->spacing, dz });
}

Vector3 Terrain_NormalAt(const Terrain *t, float x, float z) {
    float e = t->spacing;
    float dx = Terrain_HeightAt(t, x - e, z) - Terrain_HeightAt(t, x + e, z);
    float dz = Terrain_HeightAt(t, x, z - e) - Terrain_HeightAt(t, x, z + e);
    return Vector3Normalize((Vector3){ dx, 2.0f * e, dz });
}

bool Terrain_Raycast(const Terrain *t, Ray ray, float max_dist, Vector3 *hit) {
    float s = Terrain_Size(t);
    BoundingBox box = { { 0, t->min_h - 1.0f, 0 }, { s, t->max_h + 1.0f, s } };
    RayCollision rc = GetRayCollisionBox(ray, box);
    float t0 = 0.0f;
    Vector3 o = ray.position;
    bool inside = o.x >= 0 && o.x <= s && o.z >= 0 && o.z <= s && o.y >= box.min.y && o.y <= box.max.y;
    if (!inside) {
        if (!rc.hit) return false;
        t0 = rc.distance;
    }
    Vector3 dir = Vector3Normalize(ray.direction);
    float step = t->spacing * 0.5f, prev = t0;
    for (float d = t0; d <= max_dist; d += step) {
        Vector3 p = Vector3Add(o, Vector3Scale(dir, d));
        if (d > t0 && !Terrain_Contains(t, p.x, p.z)) break;      // left the grid
        if (p.y - Terrain_HeightAt(t, p.x, p.z) > 0.0f) { prev = d; continue; }
        if (d == t0) { if (hit) *hit = p; return true; }         // started underground
        float lo = prev, hi = d;                                 // narrow it down between the last two steps
        for (int i = 0; i < 12; i++) {
            float m = (lo + hi) * 0.5f;
            Vector3 q = Vector3Add(o, Vector3Scale(dir, m));
            if (q.y - Terrain_HeightAt(t, q.x, q.z) > 0.0f) lo = m; else hi = m;
        }
        if (hit) *hit = Vector3Add(o, Vector3Scale(dir, hi));
        return true;
    }
    return false;
}

// ---------- Brushes ----------

float Terrain_BrushWeight(const TerrainBrush *b, float dist) {
    if (b->radius <= 0.0f || dist >= b->radius) return 0.0f;
    float inner = b->radius * (1.0f - Clamp(b->falloff, 0.0f, 1.0f));
    if (dist <= inner) return 1.0f;
    float k = 1.0f - (dist - inner) / (b->radius - inner);
    return k * k * (3.0f - 2.0f * k);              // smoothstep: no ridge at the edge
}

void Terrain_ApplyBrush(Terrain *t, const TerrainBrush *b, float dt) {
    if (b->radius <= 0.0f || b->op >= TERRAIN_BRUSH_COUNT) return;
    int x0 = clampi((int)floorf((b->center.x - b->radius) / t->spacing), 0, t->cells);
    int x1 = clampi((int)ceilf((b->center.x + b->radius) / t->spacing), 0, t->cells);
    int z0 = clampi((int)floorf((b->center.y - b->radius) / t->spacing), 0, t->cells);
    int z1 = clampi((int)ceilf((b->center.y + b->radius) / t->spacing), 0, t->cells);
    if (b->center.x + b->radius < 0 || b->center.y + b->radius < 0) return;
    if (b->center.x - b->radius > Terrain_Size(t) || b->center.y - b->radius > Terrain_Size(t)) return;

    int w = x1 - x0 + 1, d = z1 - z0 + 1;
    float *copy = NULL;
    if (b->op == TERRAIN_BRUSH_SMOOTH) {            // smoothing reads the heights before this frame
        copy = malloc((size_t)(w + 2) * (d + 2) * sizeof *copy);
        if (!copy) return;
        for (int z = -1; z <= d; z++)
            for (int x = -1; x <= w; x++) copy[(z + 1) * (w + 2) + (x + 1)] = H(t, x0 + x, z0 + z);
    }

    for (int iz = z0; iz <= z1; iz++) {
        for (int ix = x0; ix <= x1; ix++) {
            float wx = ix * t->spacing - b->center.x, wz = iz * t->spacing - b->center.y;
            float k = Terrain_BrushWeight(b, sqrtf(wx * wx + wz * wz));
            if (k <= 0.0f) continue;
            float h = t->h[iz * t->n + ix], amt = b->strength * dt * k;
            switch (b->op) {
            case TERRAIN_BRUSH_RAISE:   set_h(t, ix, iz, h + amt); break;
            case TERRAIN_BRUSH_LOWER:   set_h(t, ix, iz, h - amt); break;
            case TERRAIN_BRUSH_SMOOTH: {
                int cx = ix - x0 + 1, cz = iz - z0 + 1;
                float sum = 0;
                for (int oz = -1; oz <= 1; oz++)
                    for (int ox = -1; ox <= 1; ox++) sum += copy[(cz + oz) * (w + 2) + (cx + ox)];
                set_h(t, ix, iz, h + (sum / 9.0f - h) * Clamp(amt, 0.0f, 1.0f));
                break;
            }
            case TERRAIN_BRUSH_FLATTEN:
                set_h(t, ix, iz, h + (b->target_height - h) * Clamp(amt, 0.0f, 1.0f));
                break;
            case TERRAIN_BRUSH_NOISE: {
                float n = Noise_Fbm3(ix * t->spacing * 0.08f, 0.5f, iz * t->spacing * 0.08f, 3);
                set_h(t, ix, iz, h + n * amt);
                break;
            }
            case TERRAIN_BRUSH_PAINT: {
                int L = clampi(b->layer, 0, TERRAIN_LAYERS - 1);
                Color c = t->splat[iz * t->n + ix];
                float wt[4] = { c.r / 255.0f, c.g / 255.0f, c.b / 255.0f, c.a / 255.0f };
                float add = Clamp(amt * 0.5f, 0.0f, 1.0f);
                float target = Clamp(wt[L] + add, 0.0f, 1.0f), rest = 1.0f - wt[L];
                for (int i = 0; i < 4; i++)
                    wt[i] = (i == L) ? target : (rest > 0.0f ? wt[i] / rest * (1.0f - target) : 0.0f);
                t->splat[iz * t->n + ix] = normalize_splat(wt);
                touch(t, ix, iz);
                break;
            }
            default: break;
            }
        }
    }
    free(copy);
    dirty_rect(t, x0, z0, x1, z1);
}

// ---------- Undo ----------

void Terrain_BeginEdit(Terrain *t) {
    size_t count = (size_t)t->n * t->n;
    if (!t->before_h) t->before_h = malloc(count * sizeof *t->before_h);
    if (!t->before_s) t->before_s = malloc(count * sizeof *t->before_s);
    if (!t->before_h || !t->before_s) { t->editing = false; return; }
    memcpy(t->before_h, t->h, count * sizeof *t->h);
    memcpy(t->before_s, t->splat, count * sizeof *t->splat);
    t->tx0 = 1; t->tx1 = 0;
    t->editing = true;
}

TerrainUndo *Terrain_EndEdit(Terrain *t) {
    if (!t->editing) return NULL;
    t->editing = false;
    if (t->tx0 > t->tx1) return NULL;
    TerrainUndo *u = calloc(1, sizeof *u);
    if (!u) return NULL;
    u->x0 = t->tx0; u->z0 = t->tz0;
    u->w = t->tx1 - t->tx0 + 1; u->d = t->tz1 - t->tz0 + 1;
    size_t count = (size_t)u->w * u->d;
    u->before_h = malloc(count * sizeof(float)); u->after_h = malloc(count * sizeof(float));
    u->before_s = malloc(count * sizeof(Color)); u->after_s = malloc(count * sizeof(Color));
    if (!u->before_h || !u->after_h || !u->before_s || !u->after_s) { Terrain_FreeUndo(u); return NULL; }
    for (int z = 0; z < u->d; z++) {
        size_t src = (size_t)(u->z0 + z) * t->n + u->x0, dst = (size_t)z * u->w;
        memcpy(u->before_h + dst, t->before_h + src, u->w * sizeof(float));
        memcpy(u->after_h + dst,  t->h + src,        u->w * sizeof(float));
        memcpy(u->before_s + dst, t->before_s + src, u->w * sizeof(Color));
        memcpy(u->after_s + dst,  t->splat + src,    u->w * sizeof(Color));
    }
    return u;
}

static void put_back(Terrain *t, const TerrainUndo *u, const float *h, const Color *s) {
    if (u->x0 + u->w > t->n || u->z0 + u->d > t->n) return;     // from another terrain
    for (int z = 0; z < u->d; z++) {
        size_t dst = (size_t)(u->z0 + z) * t->n + u->x0, src = (size_t)z * u->w;
        for (int x = 0; x < u->w; x++) {
            float v = h[src + x];
            if (v < t->min_h) t->min_h = v;
            if (v > t->max_h) t->max_h = v;
        }
        memcpy(t->h + dst, h + src, u->w * sizeof(float));
        memcpy(t->splat + dst, s + src, u->w * sizeof(Color));
    }
    dirty_rect(t, u->x0, u->z0, u->x0 + u->w - 1, u->z0 + u->d - 1);
}

void Terrain_Undo(Terrain *t, const TerrainUndo *u) { if (u) put_back(t, u, u->before_h, u->before_s); }
void Terrain_Redo(Terrain *t, const TerrainUndo *u) { if (u) put_back(t, u, u->after_h, u->after_s); }

int Terrain_UndoBytes(const TerrainUndo *u) {
    return u ? (int)sizeof *u + u->w * u->d * (int)(2 * sizeof(float) + 2 * sizeof(Color)) : 0;
}

void Terrain_FreeUndo(TerrainUndo *u) {
    if (!u) return;
    free(u->before_h); free(u->after_h); free(u->before_s); free(u->after_s);
    free(u);
}

// ---------- Look ----------

void Terrain_SetLayer(Terrain *t, int layer, Texture2D tex, Color tint, float tiling) {
    if (layer < 0 || layer >= TERRAIN_LAYERS) return;
    t->layer_tex[layer] = tex;
    t->layer_tint[layer] = tint;
    t->layer_tiling[layer] = tiling > 0.0f ? tiling : 0.25f;
}

Color Terrain_LayerTint(const Terrain *t, int layer)   { return t->layer_tint[clampi(layer, 0, TERRAIN_LAYERS - 1)]; }
float Terrain_LayerTiling(const Terrain *t, int layer) { return t->layer_tiling[clampi(layer, 0, TERRAIN_LAYERS - 1)]; }
void  Terrain_SetLayerTint(Terrain *t, int layer, Color tint) {
    if (layer >= 0 && layer < TERRAIN_LAYERS) t->layer_tint[layer] = tint;
}

// ---------- Meshes ----------

// One tile at one level of detail: a grid every 'step' samples, plus a skirt around it
static Mesh build_mesh(const Terrain *t, int tx, int tz, int step) {
    int q = TERRAIN_TILE / step, side = q + 1;
    int grid = side * side, skirt = 4 * side;
    Mesh m = { 0 };
    m.vertexCount   = grid + skirt;
    m.triangleCount = q * q * 2 + 4 * q * 2;
    m.vertices  = MemAlloc(m.vertexCount * 3 * sizeof(float));
    m.normals   = MemAlloc(m.vertexCount * 3 * sizeof(float));
    m.texcoords = MemAlloc(m.vertexCount * 2 * sizeof(float));
    m.colors    = MemAlloc(m.vertexCount * 4);
    m.indices   = MemAlloc(m.triangleCount * 3 * sizeof(unsigned short));

    int bx = tx * TERRAIN_TILE, bz = tz * TERRAIN_TILE;
    float drop = t->spacing * step * 2.0f + 1.0f;     // how far the skirt hangs
    int v = 0;
    #define PUT(ix_, iz_, dy_) do { \
        int ix = (ix_), iz = (iz_); \
        float wx = ix * t->spacing, wz = iz * t->spacing; \
        Vector3 nn = sample_normal(t, ix, iz); \
        Color sc = t->splat[iz * t->n + ix]; \
        m.vertices[v * 3 + 0] = wx; m.vertices[v * 3 + 1] = t->h[iz * t->n + ix] - (dy_); m.vertices[v * 3 + 2] = wz; \
        m.normals[v * 3 + 0] = nn.x; m.normals[v * 3 + 1] = nn.y; m.normals[v * 3 + 2] = nn.z; \
        m.texcoords[v * 2 + 0] = wx; m.texcoords[v * 2 + 1] = wz; \
        m.colors[v * 4 + 0] = sc.r; m.colors[v * 4 + 1] = sc.g; m.colors[v * 4 + 2] = sc.b; m.colors[v * 4 + 3] = sc.a; \
        v++; } while (0)

    for (int z = 0; z < side; z++)
        for (int x = 0; x < side; x++) PUT(bx + x * step, bz + z * step, 0.0f);
    // Skirt: the four edges again, lowered. Edge e runs along: 0 top (z=0), 1 bottom, 2 left (x=0), 3 right
    for (int e = 0; e < 4; e++)
        for (int i = 0; i < side; i++) {
            int x = e < 2 ? i : (e == 2 ? 0 : q), z = e < 2 ? (e == 0 ? 0 : q) : i;
            PUT(bx + x * step, bz + z * step, drop);
        }
    #undef PUT

    int k = 0;
    for (int z = 0; z < q; z++)
        for (int x = 0; x < q; x++) {
            unsigned short a = (unsigned short)(z * side + x), b = (unsigned short)(a + side);
            unsigned short c = (unsigned short)(a + 1), d = (unsigned short)(b + 1);
            m.indices[k++] = a; m.indices[k++] = b; m.indices[k++] = c;
            m.indices[k++] = c; m.indices[k++] = b; m.indices[k++] = d;
        }
    for (int e = 0; e < 4; e++)
        for (int i = 0; i < q; i++) {
            int x = e < 2 ? i : (e == 2 ? 0 : q), z = e < 2 ? (e == 0 ? 0 : q) : i;
            int x2 = e < 2 ? i + 1 : x, z2 = e < 2 ? z : i + 1;
            unsigned short top0 = (unsigned short)(z * side + x), top1 = (unsigned short)(z2 * side + x2);
            unsigned short low0 = (unsigned short)(grid + e * side + i), low1 = (unsigned short)(low0 + 1);
            m.indices[k++] = top0; m.indices[k++] = low0; m.indices[k++] = top1;
            m.indices[k++] = top1; m.indices[k++] = low0; m.indices[k++] = low1;
        }
    UploadMesh(&m, false);
    return m;
}

static void tile_build(Terrain *t, int tx, int tz) {
    Tile *tl = &t->tile[tz * t->tiles + tx];
    tile_unload(tl);
    for (int l = 0; l < LODS; l++) tl->mesh[l] = build_mesh(t, tx, tz, 1 << l);
    float lo = 1e30f, hi = -1e30f;
    for (int z = 0; z <= TERRAIN_TILE; z++)
        for (int x = 0; x <= TERRAIN_TILE; x++) {
            float h = t->h[(tz * TERRAIN_TILE + z) * t->n + tx * TERRAIN_TILE + x];
            if (h < lo) lo = h;
            if (h > hi) hi = h;
        }
    tl->min_y = lo; tl->max_y = hi;
    tl->built = true;
}

void Terrain_Draw(Terrain *t, Vector3 eye) {
    shader_init();
    float tint[TERRAIN_LAYERS * 4], tiling[TERRAIN_LAYERS];
    for (int i = 0; i < TERRAIN_LAYERS; i++) {
        tint[i * 4 + 0] = t->layer_tint[i].r / 255.0f; tint[i * 4 + 1] = t->layer_tint[i].g / 255.0f;
        tint[i * 4 + 2] = t->layer_tint[i].b / 255.0f; tint[i * 4 + 3] = 1.0f;
        tiling[i] = t->layer_tiling[i];
    }
    SetShaderValueV(shader, loc_tint, tint, SHADER_UNIFORM_VEC4, TERRAIN_LAYERS);
    SetShaderValue(shader, loc_tiling, tiling, SHADER_UNIFORM_VEC4);
    SetShaderValue(shader, loc_sun_dir, &sun_dir, SHADER_UNIFORM_VEC3);
    SetShaderValue(shader, loc_sun, &sun_col, SHADER_UNIFORM_VEC3);
    SetShaderValue(shader, loc_ambient, &amb_col, SHADER_UNIFORM_VEC3);
    SetShaderValue(shader, loc_view, &eye, SHADER_UNIFORM_VEC3);
    SetShaderValue(shader, loc_fog, &fog_col, SHADER_UNIFORM_VEC3);
    SetShaderValue(shader, loc_fog_density, &fog_density, SHADER_UNIFORM_FLOAT);

    Material mat = LoadMaterialDefault();
    mat.shader = shader;
    static const int map_of_layer[TERRAIN_LAYERS] = {
        MATERIAL_MAP_ALBEDO, MATERIAL_MAP_METALNESS, MATERIAL_MAP_NORMAL, MATERIAL_MAP_ROUGHNESS };
    for (int i = 0; i < TERRAIN_LAYERS; i++) {
        mat.maps[map_of_layer[i]].texture = t->layer_tex[i].id ? t->layer_tex[i] : white;
        mat.maps[map_of_layer[i]].color = WHITE;
    }

    rlDisableBackfaceCulling();        // skirts are seen from both sides
    if (wireframe) rlEnableWireMode();
    tiles_drawn = 0;
    float tile_m = TERRAIN_TILE * t->spacing;
    for (int tz = 0; tz < t->tiles; tz++) {
        for (int tx = 0; tx < t->tiles; tx++) {
            Tile *tl = &t->tile[tz * t->tiles + tx];
            if (!tl->built) tile_build(t, tx, tz);
            Vector3 c = { (tx + 0.5f) * tile_m, (tl->min_y + tl->max_y) * 0.5f, (tz + 0.5f) * tile_m };
            float dist = Vector3Distance(eye, c) / tile_m;
            int lod = dist < 3.0f ? 0 : dist < 6.0f ? 1 : dist < 12.0f ? 2 : 3;
            DrawMesh(tl->mesh[lod], mat, MatrixIdentity());
            tiles_drawn++;
        }
    }
    if (wireframe) rlDisableWireMode();
    rlEnableBackfaceCulling();
    // The material is a stack copy around the shared shader and borrowed textures: only its
    // own maps array is freed, never the shader (UnloadMaterial would unload it).
    RL_FREE(mat.maps);
}

// ---------- Saving ----------

bool Terrain_Write(const Terrain *t, SaveFile *sf) {
    size_t count = (size_t)t->n * t->n;
    ByteWriter *w = SaveFile_BeginSection(sf, "TRRN", (int)(16 + count * 4));
    if (!w) return false;
    Bytes_PutU32(w, FILE_VERSION);
    Bytes_PutI32(w, t->cells);
    Bytes_PutF32(w, t->spacing);
    for (size_t i = 0; i < count; i++) Bytes_PutF32(w, t->h[i]);
    if (!SaveFile_EndSection(sf)) return false;

    w = SaveFile_BeginSection(sf, "TSPL", (int)(8 + count * 4));
    if (!w) return false;
    Bytes_PutU32(w, FILE_VERSION);
    Bytes_PutBytes(w, t->splat, (int)(count * 4));
    if (!SaveFile_EndSection(sf)) return false;

    w = SaveFile_BeginSection(sf, "TLAY", 8 + TERRAIN_LAYERS * 8);
    if (!w) return false;
    Bytes_PutU32(w, FILE_VERSION);
    for (int i = 0; i < TERRAIN_LAYERS; i++) {
        Bytes_PutBytes(w, &t->layer_tint[i], 4);
        Bytes_PutF32(w, t->layer_tiling[i]);
    }
    return SaveFile_EndSection(sf);
}

Terrain *Terrain_Read(const SaveFile *sf) {
    ByteReader r;
    if (!SaveFile_Find(sf, "TRRN", &r)) return NULL;
    uint32_t version = Bytes_U32(&r);
    int cells = Bytes_I32(&r);
    float spacing = Bytes_F32(&r);
    if (!r.ok || version != FILE_VERSION || cells < TERRAIN_MIN_CELLS || cells > TERRAIN_MAX_CELLS ||
        cells % TERRAIN_TILE != 0 || !(spacing > 0.05f) || !isfinite(spacing)) {
        Log_Error("Terrain: unreadable height section");
        return NULL;
    }
    Terrain *t = Terrain_Create(cells, spacing);
    if (!t) return NULL;
    size_t count = (size_t)t->n * t->n;
    t->min_h = 1e30f; t->max_h = -1e30f;
    for (size_t i = 0; i < count; i++) {
        float h = Bytes_F32(&r);
        if (!isfinite(h)) h = 0.0f;
        t->h[i] = h;
        if (h < t->min_h) t->min_h = h;
        if (h > t->max_h) t->max_h = h;
    }
    if (!Bytes_Done(&r)) { Log_Error("Terrain: height section is the wrong size"); Terrain_Free(t); return NULL; }

    if (SaveFile_Find(sf, "TSPL", &r) && Bytes_U32(&r) == FILE_VERSION) {
        Bytes_Get(&r, t->splat, (int)(count * 4));
        if (!r.ok) for (size_t i = 0; i < count; i++) t->splat[i] = (Color){ 255, 0, 0, 0 };
    }
    if (SaveFile_Find(sf, "TLAY", &r) && Bytes_U32(&r) == FILE_VERSION) {
        for (int i = 0; i < TERRAIN_LAYERS; i++) {
            Color c; float k;
            Bytes_Get(&r, &c, 4);
            k = Bytes_F32(&r);
            if (!r.ok) break;
            t->layer_tint[i] = c;
            t->layer_tiling[i] = (isfinite(k) && k > 0.0f) ? k : 0.25f;
        }
    }
    return t;
}

// ---------- Terrain files: JSON plus raw sidecars ----------
//
// Terrain_Save writes "<name>.terrain" as JSON (see terrain.h) and the two big arrays
// next to it as raw files. Terrain_Load also still reads the old binary section files.

#define JSON_FORMAT     2
#define JSON_MAX_BYTES  (1 << 20)            // the description is tiny; refuse anything huge
#define PATH_MAX_LEN    1024

// The folder part of 'path' (with its trailing slash), or "" when there is none.
static void path_dir(const char *path, char *out, size_t cap) {
    const char *slash = NULL;
    for (const char *p = path; *p; p++) if (*p == '/' || *p == '\\') slash = p;
    size_t len = slash ? (size_t)(slash - path) + 1 : 0;
    if (len >= cap) len = 0;
    memcpy(out, path, len);
    out[len] = '\0';
}

// The file name of 'path' without its last extension: "a/main.terrain" -> "main".
static void path_stem(const char *path, char *out, size_t cap) {
    const char *name = path;
    for (const char *p = path; *p; p++) if (*p == '/' || *p == '\\') name = p + 1;
    const char *dot = strrchr(name, '.');
    size_t len = (dot && dot != name) ? (size_t)(dot - name) : strlen(name);
    if (len >= cap) len = cap - 1;
    memcpy(out, name, len);
    out[len] = '\0';
}

// A sidecar name must be a plain file name in the JSON file's folder.
static bool sidecar_name_ok(const char *name) {
    if (!name || !name[0] || strcmp(name, ".") == 0 || strcmp(name, "..") == 0) return false;
    if (strlen(name) > 255) return false;
    for (const char *p = name; *p; p++) if (*p == '/' || *p == '\\' || *p == ':') return false;
    return true;
}

// Write 'len' bytes to "<path>.tmp", then put it in place of 'path'.
static bool write_file_replace(const char *path, const void *data, size_t len) {
    char tmp[PATH_MAX_LEN + 8];
    if (snprintf(tmp, sizeof tmp, "%s.tmp", path) >= (int)sizeof tmp) return false;
    FILE *f = fopen(tmp, "wb");
    if (!f) { Log_Error("Terrain: cannot write %s", tmp); return false; }
    bool ok = fwrite(data, 1, len, f) == len;
    ok = (fclose(f) == 0) && ok;
    if (!ok) { Log_Error("Terrain: writing %s failed (disk full?)", tmp); remove(tmp); return false; }
    if (rename(tmp, path) != 0) {
        remove(path);                         // Windows: rename() will not replace a file
        if (rename(tmp, path) != 0) {
            Log_Error("Terrain: could not rename %s", tmp);
            remove(tmp);
            return false;
        }
    }
    return true;
}

// Read a whole file of exactly 'expect' bytes into 'out'. False (with a message) otherwise.
static bool read_file_exact(const char *path, void *out, size_t expect) {
    FILE *f = fopen(path, "rb");
    if (!f) { Log_Error("Terrain: missing data file %s", path); return false; }
    bool ok = false;
    long size = -1;
    if (fseek(f, 0, SEEK_END) == 0) size = ftell(f);
    if (size < 0 || fseek(f, 0, SEEK_SET) != 0) {
        Log_Error("Terrain: cannot read %s", path);
    } else if ((unsigned long)size != expect) {
        Log_Error("Terrain: %s is %ld bytes, expected %zu", path, size, expect);
    } else if (fread(out, 1, expect, f) != expect) {
        Log_Error("Terrain: cannot read %s", path);
    } else {
        ok = true;
    }
    fclose(f);
    return ok;
}

static cJSON *color_json(Color c) {
    const int v[4] = { c.r, c.g, c.b, c.a };
    return cJSON_CreateIntArray(v, 4);
}

static bool terrain_save_json(const Terrain *t, const char *path) {
    char dir[PATH_MAX_LEN], stem[256], hname[300], sname[300], hpath[PATH_MAX_LEN + 300], spath[PATH_MAX_LEN + 300];
    if (strlen(path) >= PATH_MAX_LEN) { Log_Error("Terrain: path too long: %s", path); return false; }
    path_dir(path, dir, sizeof dir);
    path_stem(path, stem, sizeof stem);
    snprintf(hname, sizeof hname, "%s.heights.raw", stem);
    snprintf(sname, sizeof sname, "%s.splat.raw", stem);
    snprintf(hpath, sizeof hpath, "%s%s", dir, hname);
    snprintf(spath, sizeof spath, "%s%s", dir, sname);

    // Sidecars first: the JSON only points at them once they are complete.
    size_t count = (size_t)t->n * t->n;
    uint8_t *buf = malloc(count * 4);
    if (!buf) return false;
    for (size_t i = 0; i < count; i++) {
        uint32_t u; memcpy(&u, &t->h[i], 4);
        buf[i * 4 + 0] = (uint8_t)(u);
        buf[i * 4 + 1] = (uint8_t)(u >> 8);
        buf[i * 4 + 2] = (uint8_t)(u >> 16);
        buf[i * 4 + 3] = (uint8_t)(u >> 24);
    }
    bool ok = write_file_replace(hpath, buf, count * 4);
    free(buf);
    if (!ok) return false;
    if (!write_file_replace(spath, t->splat, count * sizeof *t->splat)) return false;

    cJSON *doc = cJSON_CreateObject();
    if (!doc) return false;
    cJSON_AddNumberToObject(doc, "format", JSON_FORMAT);
    cJSON_AddNumberToObject(doc, "cells", t->cells);
    cJSON_AddNumberToObject(doc, "spacing", t->spacing);
    cJSON *layers = cJSON_AddArrayToObject(doc, "layers");
    for (int i = 0; layers && i < TERRAIN_LAYERS; i++) {
        cJSON *l = cJSON_CreateObject();
        if (!l) break;
        cJSON_AddItemToObject(l, "tint", color_json(t->layer_tint[i]));
        cJSON_AddNumberToObject(l, "tiling", t->layer_tiling[i]);
        cJSON_AddItemToArray(layers, l);
    }
    cJSON_AddStringToObject(doc, "heights", hname);
    cJSON_AddStringToObject(doc, "heights_type", "f32le");
    cJSON_AddStringToObject(doc, "splat", sname);
    cJSON_AddStringToObject(doc, "splat_type", "rgba8");
    char *text = cJSON_Print(doc);
    cJSON_Delete(doc);
    if (!text) return false;
    ok = write_file_replace(path, text, strlen(text));
    cJSON_free(text);
    return ok;
}

// Reads a JSON number that must be a whole number in [lo, hi].
static bool json_int(const cJSON *doc, const char *key, int lo, int hi, int *out) {
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(doc, key);
    if (!cJSON_IsNumber(v) || !isfinite(v->valuedouble) || v->valuedouble != floor(v->valuedouble) ||
        v->valuedouble < lo || v->valuedouble > hi) return false;
    *out = (int)v->valuedouble;
    return true;
}

static bool json_layers(Terrain *t, const cJSON *layers, const char *path) {
    if (!layers) return true;                       // optional: defaults stay
    if (!cJSON_IsArray(layers) || cJSON_GetArraySize(layers) > TERRAIN_LAYERS) {
        Log_Error("Terrain: %s: \"layers\" must be an array of at most %d layers", path, TERRAIN_LAYERS);
        return false;
    }
    int i = 0;
    const cJSON *l;
    cJSON_ArrayForEach(l, layers) {
        const cJSON *tint = cJSON_GetObjectItemCaseSensitive(l, "tint");
        const cJSON *tiling = cJSON_GetObjectItemCaseSensitive(l, "tiling");
        if (!cJSON_IsObject(l) || !cJSON_IsArray(tint) || cJSON_GetArraySize(tint) != 4 ||
            !cJSON_IsNumber(tiling) || !isfinite(tiling->valuedouble) || !(tiling->valuedouble > 0.0) ||
            tiling->valuedouble > 1e6) {
            Log_Error("Terrain: %s: layer %d needs \"tint\":[r,g,b,a] and a positive \"tiling\"", path, i);
            return false;
        }
        unsigned char c[4];
        for (int k = 0; k < 4; k++) {
            const cJSON *v = cJSON_GetArrayItem(tint, k);
            if (!cJSON_IsNumber(v) || !(v->valuedouble >= 0.0 && v->valuedouble <= 255.0) ||
                v->valuedouble != floor(v->valuedouble)) {
                Log_Error("Terrain: %s: layer %d tint values must be whole numbers 0..255", path, i);
                return false;
            }
            c[k] = (unsigned char)v->valuedouble;
        }
        t->layer_tint[i] = (Color){ c[0], c[1], c[2], c[3] };
        t->layer_tiling[i] = (float)tiling->valuedouble;
        i++;
    }
    return true;
}

static const char *json_sidecar(const cJSON *doc, const char *key, const char *type_key,
                                const char *type, const char *path) {
    const cJSON *name = cJSON_GetObjectItemCaseSensitive(doc, key);
    if (!cJSON_IsString(name) || !sidecar_name_ok(name->valuestring)) {
        Log_Error("Terrain: %s: \"%s\" must be a file name next to it", path, key);
        return NULL;
    }
    const cJSON *ty = cJSON_GetObjectItemCaseSensitive(doc, type_key);
    if (ty && !(cJSON_IsString(ty) && strcmp(ty->valuestring, type) == 0)) {
        Log_Error("Terrain: %s: \"%s\" must be \"%s\"", path, type_key, type);
        return NULL;
    }
    return name->valuestring;
}

static Terrain *terrain_load_json(const char *text, const char *path) {
    cJSON *doc = cJSON_Parse(text);
    if (!cJSON_IsObject(doc)) {
        Log_Error("Terrain: %s is not valid JSON", path);
        cJSON_Delete(doc);
        return NULL;
    }
    Terrain *t = NULL;
    uint8_t *buf = NULL;
    int format, cells;
    const cJSON *sp = cJSON_GetObjectItemCaseSensitive(doc, "spacing");
    if (!json_int(doc, "format", 0, 1 << 30, &format)) {
        Log_Error("Terrain: %s: \"format\" must be a whole number", path); goto fail;
    }
    if (format != JSON_FORMAT) {
        Log_Error("Terrain: %s: format %d is not supported (this engine reads %d)", path, format, JSON_FORMAT);
        goto fail;
    }
    if (!json_int(doc, "cells", TERRAIN_MIN_CELLS, TERRAIN_MAX_CELLS, &cells) || cells % TERRAIN_TILE != 0) {
        Log_Error("Terrain: %s: \"cells\" must be a multiple of %d from %d to %d",
                  path, TERRAIN_TILE, TERRAIN_MIN_CELLS, TERRAIN_MAX_CELLS);
        goto fail;
    }
    if (!cJSON_IsNumber(sp) || !isfinite(sp->valuedouble) || !(sp->valuedouble > 0.05) || sp->valuedouble > 1e4) {
        Log_Error("Terrain: %s: \"spacing\" must be a number above 0.05", path);
        goto fail;
    }
    const char *hname = json_sidecar(doc, "heights", "heights_type", "f32le", path);
    const char *sname = json_sidecar(doc, "splat", "splat_type", "rgba8", path);
    if (!hname || !sname) goto fail;

    t = Terrain_Create(cells, (float)sp->valuedouble);
    if (!t) { Log_Error("Terrain: out of memory loading %s", path); goto fail; }
    if (!json_layers(t, cJSON_GetObjectItemCaseSensitive(doc, "layers"), path)) goto fail;

    char dir[PATH_MAX_LEN], side[PATH_MAX_LEN + 300];
    path_dir(path, dir, sizeof dir);
    size_t count = (size_t)t->n * t->n;

    snprintf(side, sizeof side, "%s%s", dir, hname);
    buf = malloc(count * 4);
    if (!buf || !read_file_exact(side, buf, count * 4)) goto fail;
    t->min_h = 1e30f; t->max_h = -1e30f;
    for (size_t i = 0; i < count; i++) {
        uint32_t u = (uint32_t)buf[i * 4] | (uint32_t)buf[i * 4 + 1] << 8 |
                     (uint32_t)buf[i * 4 + 2] << 16 | (uint32_t)buf[i * 4 + 3] << 24;
        float h; memcpy(&h, &u, 4);
        if (!isfinite(h)) {
            Log_Error("Terrain: %s holds a bad height at sample %zu", side, i);
            goto fail;
        }
        t->h[i] = h;
        if (h < t->min_h) t->min_h = h;
        if (h > t->max_h) t->max_h = h;
    }

    snprintf(side, sizeof side, "%s%s", dir, sname);
    if (!read_file_exact(side, t->splat, count * sizeof *t->splat)) goto fail;

    free(buf);
    cJSON_Delete(doc);
    return t;
fail:
    free(buf);
    Terrain_Free(t);
    cJSON_Delete(doc);
    return NULL;
}

bool Terrain_Save(const Terrain *t, const char *path) {
    bool ok = t && path && terrain_save_json(t, path);
    if (!ok) Log_Error("Terrain: could not save %s", path ? path : "(null)");
    return ok;
}

// The old binary format: a SaveFile with the TRRN/TSPL/TLAY sections.
static Terrain *terrain_load_binary(const char *path) {
    SaveFile *sf = SaveFile_Load(path);
    if (!sf) { Log_Error("Terrain: %s is neither a terrain JSON file nor a save file", path); return NULL; }
    Terrain *t = Terrain_Read(sf);
    SaveFile_Free(sf);
    return t;
}

Terrain *Terrain_Load(const char *path) {
    if (!path) return NULL;
    FILE *f = fopen(path, "rb");
    if (!f) { Log_Error("Terrain: cannot open %s", path); return NULL; }
    // JSON when the first non-space character (after an optional UTF-8 mark) is '{'.
    int c = fgetc(f);
    if (c == 0xEF && fgetc(f) == 0xBB && fgetc(f) == 0xBF) c = fgetc(f);
    while (c == ' ' || c == '\t' || c == '\r' || c == '\n') c = fgetc(f);
    if (c != '{') { fclose(f); return terrain_load_binary(path); }

    char *text = NULL;
    long size = -1;
    if (fseek(f, 0, SEEK_END) == 0) size = ftell(f);
    if (size < 0 || size > JSON_MAX_BYTES || fseek(f, 0, SEEK_SET) != 0) {
        Log_Error("Terrain: %s is unreadable or too big for a terrain description", path);
        fclose(f);
        return NULL;
    }
    text = malloc((size_t)size + 1);
    if (!text || fread(text, 1, (size_t)size, f) != (size_t)size) {
        Log_Error("Terrain: cannot read %s", path);
        free(text);
        fclose(f);
        return NULL;
    }
    fclose(f);
    text[size] = '\0';
    Terrain *t = terrain_load_json(text, path);
    free(text);
    return t;
}
