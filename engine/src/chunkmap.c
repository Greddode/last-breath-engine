#include "engine/chunkmap.h"
#include "engine/log.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <rlgl.h>

#define LOADS_PER_FRAME   1
#define MESHES_PER_FRAME  2

static int chunk_coord(float w) { return (int)floorf(w / (float)CHUNK_N); }

// ---------- Edit map (open-addressing hash table) ----------

static uint32_t hash3(int x, int y, int z) {
    return (uint32_t)x * 73856093u ^ (uint32_t)y * 19349663u ^ (uint32_t)z * 83492791u;
}

// Find the slot for (x, y, z) in a table of 'cap' slots: the matching slot, or the empty
// slot where it would go. Never NULL while the table has an empty slot (it always does).
static VoxelEdit *probe(VoxelEdit *table, int cap, int x, int y, int z) {
    uint32_t mask = (uint32_t)cap - 1;
    uint32_t i = hash3(x, y, z) & mask;
    for (int n = 0; n < cap; n++) {
        VoxelEdit *e = &table[i];
        if (!e->used || (e->x == x && e->y == y && e->z == z)) return e;
        i = (i + 1) & mask;                       // linear probing: try the next slot
    }
    return NULL;
}

// Double the table: every edit moves to its slot in the bigger one
static bool grow_edits(ChunkMap *m) {
    int cap = m->edit_cap * 2;
    if (cap > CHUNKMAP_EDITS_LIMIT) return false;
    VoxelEdit *bigger = calloc((size_t)cap, sizeof(VoxelEdit));
    if (!bigger) return false;
    for (int i = 0; i < m->edit_cap; i++) {
        const VoxelEdit *e = &m->edits[i];
        if (e->used) *probe(bigger, cap, e->x, e->y, e->z) = *e;
    }
    free(m->edits);
    m->edits = bigger;
    m->edit_cap = cap;
    return true;
}

// The edit for (x, y, z), or NULL. With 'create', makes room for a new one if needed
// (the returned slot is then unused until the caller fills it).
static VoxelEdit *find_edit(ChunkMap *m, int x, int y, int z, bool create) {
    if (!m->edits) return NULL;
    VoxelEdit *e = probe(m->edits, m->edit_cap, x, y, z);
    if (e && e->used) return e;
    if (!create) return NULL;
    if (m->edit_count >= m->edit_cap / 4 * 3) {   // keep the table under 75% full
        if (!grow_edits(m)) return NULL;
        e = probe(m->edits, m->edit_cap, x, y, z);
    }
    return e;
}

// ---------- Setup ----------

void ChunkMap_Init(ChunkMap *m, DensityFn fn, ChunkFillFn fill, void *user,
                   int radius, int vradius, int min_cy, int max_cy) {
    *m = (ChunkMap){ 0 };
    m->fn = fn;
    m->fill = fill;
    m->user = user;
    m->radius = radius;
    m->vradius = vradius < 0 ? 0 : vradius;
    m->min_cy = min_cy;
    m->max_cy = max_cy < min_cy ? min_cy : max_cy;
    m->edits = calloc(CHUNKMAP_EDITS_START, sizeof(VoxelEdit));   // calloc: every slot starts unused
    m->edit_cap = m->edits ? CHUNKMAP_EDITS_START : 0;
    if (!m->edits) Log_Error("Could not allocate the edit map");
}

// ---------- Finding a loaded chunk ----------
// Collision asks "which chunk holds this point?" thousands of times a frame, so loaded chunks
// are kept in a small hash table keyed by their coordinates, plus the last answer.

static uint32_t chunk_hash(int cx, int cy, int cz) {
    return ((uint32_t)cx * 73856093u ^ (uint32_t)cy * 19349663u ^ (uint32_t)cz * 83492791u)
           & (CHUNKMAP_LOOKUP - 1);
}

static void lookup_insert(ChunkMap *m, Chunk *c) {
    uint32_t i = chunk_hash(c->cx, c->cy, c->cz);
    while (m->lookup[i]) i = (i + 1) & (CHUNKMAP_LOOKUP - 1);   // linear probing
    m->lookup[i] = c;
}

// After unloading, rebuild the table (removing from an open-addressing table is fiddly;
// rebuilding a few hundred entries is quick, and unloads are rare)
static void lookup_rebuild(ChunkMap *m) {
    memset(m->lookup, 0, sizeof m->lookup);
    for (int i = 0; i < m->count; i++) lookup_insert(m, m->slots[i]);
    m->last = NULL;
}

Chunk *ChunkMap_Get(ChunkMap *m, int cx, int cy, int cz) {
    Chunk *c = m->last;
    if (c && c->cx == cx && c->cy == cy && c->cz == cz) return c;
    for (uint32_t i = chunk_hash(cx, cy, cz); (c = m->lookup[i]) != NULL; i = (i + 1) & (CHUNKMAP_LOOKUP - 1)) {
        if (c->cx == cx && c->cy == cy && c->cz == cz) { m->last = c; return c; }
    }
    return NULL;
}

bool ChunkMap_Sample(ChunkMap *m, float x, float y, float z, float *out) {
    Chunk *c = ChunkMap_Get(m, chunk_coord(x), chunk_coord(y), chunk_coord(z));
    return c && Chunk_Sample(c, x, y, z, out);
}

// ---------- Voxel edits ----------

bool ChunkMap_SetVoxel(ChunkMap *m, int x, int y, int z, float density, VoxelMaterial mat) {
    density = Voxel_ClampDensity(density);

    VoxelEdit *e = find_edit(m, x, y, z, true);
    if (!e) {
        Log_Error("Edit map full: voxel (%d, %d, %d) not changed", x, y, z);
        return false;
    }
    if (!e->used) { e->used = true; e->x = x; e->y = y; e->z = z; m->edit_count++; }
    e->density  = density;
    e->material = mat;

    // A voxel on a chunk border is stored in up to 8 neighbouring chunks: update them all
    int cx0 = chunk_coord((float)x), cy0 = chunk_coord((float)y), cz0 = chunk_coord((float)z);
    for (int cz = cz0 - 1; cz <= cz0; cz++)
    for (int cy = cy0 - 1; cy <= cy0; cy++)
    for (int cx = cx0 - 1; cx <= cx0; cx++) {
        Chunk *c = ChunkMap_Get(m, cx, cy, cz);
        if (c) Chunk_SetVoxel(c, x, y, z, density, mat);   // false if outside: fine
    }
    return true;
}

void ChunkMap_GetVoxel(ChunkMap *m, int x, int y, int z, float *density, VoxelMaterial *mat) {
    float d; VoxelMaterial v = 0;

    const VoxelEdit *e = find_edit(m, x, y, z, false);
    if (e) {
        d = e->density; v = e->material;                     // 1. a player changed it
    } else {
        Chunk *c = ChunkMap_Get(m, chunk_coord((float)x), chunk_coord((float)y), chunk_coord((float)z));
        if (!c || !Chunk_GetVoxel(c, x, y, z, &d, &v)) {
            d = Voxel_ClampDensity(m->fn((float)x, (float)y, (float)z, m->user, &v));  // 3. generator
        }                                                    // 2. otherwise the loaded chunk
    }
    if (density) *density = d;
    if (mat)     *mat     = v;
}

int ChunkMap_EditCount(const ChunkMap *m)    { return m->edit_count; }
int ChunkMap_EditCapacity(const ChunkMap *m) { return m->edits ? m->edit_cap : 0; }

bool ChunkMap_EditAt(const ChunkMap *m, int slot, VoxelEdit *out) {
    if (!m->edits || slot < 0 || slot >= m->edit_cap || !m->edits[slot].used) return false;
    *out = m->edits[slot];
    return true;
}

// ---------- Streaming ----------

void ChunkMap_Update(ChunkMap *m, float px, float py, float pz) {
    int pcx = chunk_coord(px), pcy = chunk_coord(py), pcz = chunk_coord(pz);
    int r = m->radius, vr = m->vradius;

    // 1. Unload far chunks (one more than the load radius, so the border doesn't flicker).
    //    Edits live in the edit map, so edited chunks can unload too: they get them back on reload.
    bool unloaded = false;
    for (int i = 0; i < m->count; ) {
        Chunk *c = m->slots[i];
        if (abs(c->cx - pcx) > r + 1 || abs(c->cz - pcz) > r + 1 || abs(c->cy - pcy) > vr + 1) {
            Chunk_Free(c);
            free(c);
            m->slots[i] = m->slots[--m->count];   // swap in the last one, recheck slot i
            unloaded = true;
        } else {
            i++;
        }
    }
    if (unloaded) lookup_rebuild(m);

    // 2. Load the nearest missing chunk(s)
    int cy0 = pcy - vr < m->min_cy ? m->min_cy : pcy - vr;
    int cy1 = pcy + vr > m->max_cy ? m->max_cy : pcy + vr;
    for (int n = 0; n < LOADS_PER_FRAME; n++) {
        if (m->count >= CHUNKMAP_MAX) break;

        int bestx = 0, besty = 0, bestz = 0, bestd = 1 << 30;
        bool found = false;
        for (int dz = -r; dz <= r; dz++)
        for (int dx = -r; dx <= r; dx++) {
            int flat = dx * dx + dz * dz;
            if (flat > r * r || flat >= bestd) continue;       // round view, nearest first
            for (int cy = cy0; cy <= cy1; cy++) {
                int dy = cy - pcy;
                int d = flat + dy * dy;
                if (d >= bestd || ChunkMap_Get(m, pcx + dx, cy, pcz + dz)) continue;
                bestx = pcx + dx; besty = cy; bestz = pcz + dz; bestd = d; found = true;
            }
        }
        if (!found) break;

        Chunk *c = malloc(sizeof(Chunk));
        if (!c) { Log_Error("Out of memory loading chunk"); break; }
        Chunk_Init(c, bestx, besty, bestz);
        if (m->fill) Chunk_FillWith(c, m->fill, m->user);
        else         Chunk_Fill(c, m->fn, m->user);

        // Apply every player edit that lands in this chunk. Order doesn't matter: the map
        // holds only the latest value per voxel. Looking up each of the chunk's 17^3 voxels
        // costs the same however big the edit map grows (scanning the table would not).
        if (m->edit_count > 0) {
            int ox = bestx * CHUNK_N, oy = besty * CHUNK_N, oz = bestz * CHUNK_N;
            for (int z = 0; z < CHUNK_S; z++)
            for (int y = 0; y < CHUNK_S; y++)
            for (int x = 0; x < CHUNK_S; x++) {
                const VoxelEdit *e = find_edit(m, ox + x, oy + y, oz + z, false);
                if (e) Chunk_SetVoxel(c, e->x, e->y, e->z, e->density, e->material);
            }
        }

        c->dirty = true;
        m->slots[m->count++] = c;
        lookup_insert(m, c);
    }

    // 3. Remesh the nearest dirty chunk(s)
    for (int n = 0; n < MESHES_PER_FRAME; n++) {
        Chunk *best = NULL;
        int bestd = 1 << 30;
        for (int i = 0; i < m->count; i++) {
            Chunk *c = m->slots[i];
            if (!c->dirty) continue;
            int dx = c->cx - pcx, dy = c->cy - pcy, dz = c->cz - pcz;
            int d = dx * dx + dy * dy + dz * dz;
            if (d < bestd) { bestd = d; best = c; }
        }
        if (!best) break;
        Chunk_Remesh(best);
    }
}

// ---------- Drawing ----------

// Which chunks can the camera see? A chunk is a sphere around its centre; the view is a cone
// around the look direction, wide enough to hold the whole screen (its corners included).
// Chunks behind the camera or off to the side are skipped: about half of them, every frame.
typedef struct { Vector3 eye, fwd; float cos_half, sin_half; } ViewCone;

#define CHUNK_RADIUS (CHUNK_N * 0.8660254f)   // half the diagonal of a 16 m cube

static ViewCone MakeCone(Camera3D cam) {
    ViewCone v;
    v.eye = cam.position;
    Vector3 f = { cam.target.x - cam.position.x, cam.target.y - cam.position.y, cam.target.z - cam.position.z };
    float len = sqrtf(f.x * f.x + f.y * f.y + f.z * f.z);
    if (len < 1e-6f) len = 1.0f;
    v.fwd = (Vector3){ f.x / len, f.y / len, f.z / len };
    float aspect = GetScreenHeight() > 0 ? (float)GetScreenWidth() / (float)GetScreenHeight() : 1.0f;
    float ty = tanf(cam.fovy * 0.5f * DEG2RAD);
    float half = atanf(ty * sqrtf(1.0f + aspect * aspect));       // angle to the screen's corner
    v.cos_half = cosf(half);
    v.sin_half = sinf(half);
    return v;
}

static bool InCone(const ViewCone *v, const Chunk *c) {
    float cx = (c->cx + 0.5f) * CHUNK_N - v->eye.x;
    float cy = (c->cy + 0.5f) * CHUNK_N - v->eye.y;
    float cz = (c->cz + 0.5f) * CHUNK_N - v->eye.z;
    float along = cx * v->fwd.x + cy * v->fwd.y + cz * v->fwd.z;      // distance ahead of us
    if (along < -CHUNK_RADIUS) return false;                          // wholly behind
    float d2 = cx * cx + cy * cy + cz * cz;
    float side = sqrtf(fmaxf(d2 - along * along, 0.0f));              // distance from the view axis
    // The sphere touches the cone if its centre is within radius of the cone's edge
    return side * v->cos_half - along * v->sin_half <= CHUNK_RADIUS;
}

void ChunkMap_Draw(ChunkMap *m, Camera3D cam) {
    Voxel_SetCamera(cam.position);
    ViewCone v = MakeCone(cam);
    m->drawn = 0;
    for (int i = 0; i < m->count; i++) {
        const Chunk *c = m->slots[i];
        if (!c->has_model || !InCone(&v, c)) continue;
        Chunk_Draw(c);
        m->drawn++;
    }
}

void ChunkMap_DrawLiquids(const ChunkMap *m, Camera3D cam) {
    ViewCone v = MakeCone(cam);
    rlDisableDepthMask();            // see-through: don't hide what lies behind
    rlDisableBackfaceCulling();      // seen from above and from underwater alike
    for (int i = 0; i < m->count; i++)
        if (m->slots[i]->has_liquid && InCone(&v, m->slots[i])) Chunk_DrawLiquid(m->slots[i]);
    rlEnableBackfaceCulling();
    rlEnableDepthMask();
}

void ChunkMap_Free(ChunkMap *m) {
    for (int i = 0; i < m->count; i++) {
        Chunk_Free(m->slots[i]);
        free(m->slots[i]);
    }
    m->count = 0;
    memset(m->lookup, 0, sizeof m->lookup);
    m->last = NULL;
    free(m->edits);
    m->edits = NULL;
    m->edit_count = 0;
    m->edit_cap = 0;
}
