#include "engine/voxel.h"
#include "engine/log.h"
#include "mc_table.h"
#include <rlgl.h>
#include <math.h>
#include <string.h>

#define IDX(x, y, z) ((x) + CHUNK_S * ((y) + CHUNK_S * (z)))

typedef struct { float x, y, z; } V3;

typedef struct {
    float         *v;      // xyz per vertex
    unsigned char *col;    // rgba per vertex
    float         *uv;     // per vertex: x = atlas tile (-1 = plain colour), y unused
    float         *n;      // xyz normal per vertex (picks the texture's projection)
    int            count;  // vertices written
    int            cap;    // vertices allowed
} MeshBuf;

static MeshBuf MeshBuf_Alloc(int cap) {
    MeshBuf m = { 0 };
    m.v   = MemAlloc(cap * 3 * sizeof(float));
    m.col = MemAlloc(cap * 4);
    m.uv  = MemAlloc(cap * 2 * sizeof(float));
    m.n   = MemAlloc(cap * 3 * sizeof(float));
    m.cap = cap;
    return m;
}

// One vertex: the material's colour with the light baked in, the light alone ('k'), and the
// tile (-1: none). With textures on, the shader draws tile x k; with them off, the colour.
// Both are stored, so textures can be switched without rebuilding any mesh.
static void put_vertex(MeshBuf *m, V3 p, V3 n, Color c, float k, int tile) {
    int vi = m->count++;
    m->v[vi * 3 + 0] = p.x;  m->v[vi * 3 + 1] = p.y;  m->v[vi * 3 + 2] = p.z;
    m->n[vi * 3 + 0] = n.x;  m->n[vi * 3 + 1] = n.y;  m->n[vi * 3 + 2] = n.z;
    m->uv[vi * 2 + 0] = (float)tile;
    m->uv[vi * 2 + 1] = k;
    m->col[vi * 4 + 0] = c.r; m->col[vi * 4 + 1] = c.g; m->col[vi * 4 + 2] = c.b; m->col[vi * 4 + 3] = c.a;
}

// ---------- Material palette ----------

typedef struct { Color side, top; int side_tile, top_tile; } MaterialLook;

static MaterialLook palette[VOXEL_MAT_MAX + 1];   // the extra last entry: "not a material"
static VoxelShape   shapes[VOXEL_MAT_MAX];      // zero = VOXEL_SHAPE_SMOOTH
static bool         palette_ready = false;

// Meshing reads materials straight out of chunk data; a number too big for the tables
// (a damaged save, say) draws as "not a material" instead of reading past the array.
static const MaterialLook *Look(VoxelMaterial id) {
    return &palette[id < VOXEL_MAT_MAX ? id : VOXEL_MAT_MAX];
}

static void palette_init(void) {
    if (palette_ready) return;
    Color missing = { 255, 0, 255, 255 };          // magenta: "you forgot to register this"
    for (int i = 0; i <= VOXEL_MAT_MAX; i++) palette[i] = (MaterialLook){ missing, missing, -1, -1 };
    palette_ready = true;
}

void Voxel_SetMaterial(VoxelMaterial id, Color side, Color top) {
    palette_init();
    if (id >= VOXEL_MAT_MAX) return;
    palette[id].side = side;
    palette[id].top  = top;
}

void Voxel_SetTiles(VoxelMaterial id, int side_tile, int top_tile) {
    palette_init();
    if (id >= VOXEL_MAT_MAX) return;
    palette[id].side_tile = side_tile;
    palette[id].top_tile  = top_tile;
}

static bool liquids[VOXEL_MAT_MAX];
static Color light = { 255, 255, 255, 255 };

void Voxel_SetLiquid(VoxelMaterial id, bool liquid) { if (id < VOXEL_MAT_MAX) liquids[id] = liquid; }
bool Voxel_IsLiquid(VoxelMaterial id)               { return id < VOXEL_MAT_MAX && liquids[id]; }

void  Voxel_SetLight(Color c) { light = c; }
Color Voxel_Light(void)       { return light; }

void Voxel_SetShape(VoxelMaterial id, VoxelShape shape) { if (id < VOXEL_MAT_MAX) shapes[id] = shape; }
bool Voxel_IsCube(VoxelMaterial id)                     { return id < VOXEL_MAT_MAX && shapes[id] == VOXEL_SHAPE_CUBE; }

// ---------- The renderer: one shader and one atlas for every chunk ----------

static Shader    shader;
static bool      shader_ready = false;
static Texture2D atlas;
static int       atlas_tile_px, atlas_cols;
static bool      atlas_ready = false;
static int       loc_cam, loc_fog_color, loc_fog_range, loc_atlas, loc_use_tex;
static bool      textures_on = true;

static void SendUseTextures(void);

// Vertex: project the texture along whichever world axis the triangle faces most (its normal
// is the same at all three corners, so the whole triangle uses one axis). Marching cubes
// makes arbitrary triangles with no texture coordinates; this gives every one of them some.
static const char *VS =
    "#version 330\n"
    "in vec3 vertexPosition; in vec2 vertexTexCoord; in vec3 vertexNormal; in vec4 vertexColor;\n"
    "uniform mat4 mvp; uniform mat4 matModel;\n"
    "out vec3 fragPos; out vec2 fragUV; out vec4 fragColor; out float fragLight; flat out int fragTile;\n"
    "void main() {\n"
    "    fragPos = (matModel * vec4(vertexPosition, 1.0)).xyz;\n"
    "    vec3 p = fragPos + 0.5;                     // block faces sit at .5: line tiles up with blocks\n"
    "    vec3 n = abs(vertexNormal);\n"
    "    if (n.y >= n.x && n.y >= n.z) fragUV = p.xz;          // floors and ceilings\n"
    "    else if (n.x >= n.z)         fragUV = vec2(p.z, -p.y); // walls facing east or west\n"
    "    else                         fragUV = vec2(p.x, -p.y); // walls facing north or south\n"
    "    fragColor = vertexColor;\n"
    "    fragLight = vertexTexCoord.y;\n"
    "    fragTile  = int(floor(vertexTexCoord.x + 0.5));\n"
    "    gl_Position = mvp * vec4(vertexPosition, 1.0);\n"
    "}\n";

// Fragment: one atlas lookup, then the light, then distance fog.
static const char *FS =
    "#version 330\n"
    "in vec3 fragPos; in vec2 fragUV; in vec4 fragColor; in float fragLight; flat in int fragTile;\n"
    "uniform sampler2D texture0; uniform vec4 colDiffuse;\n"
    "uniform vec3 camPos; uniform vec3 fogColor; uniform vec2 fogRange;\n"
    "uniform vec4 atlasInfo;   // tile size in pixels, tiles per row, atlas size in pixels, max mipmap level\n"
    "uniform int useTextures;\n"
    "out vec4 finalColor;\n"
    "void main() {\n"
    "    // Mipmap level from the UNWRAPPED coordinates: fract() jumps at every tile edge and\n"
    "    // would pick the smallest mipmap there, drawing a seam.\n"
    "    vec2  t   = fragUV * atlasInfo.x;\n"
    "    vec2  dx  = dFdx(t), dy = dFdy(t);\n"
    "    float lod = clamp(0.5 * log2(max(max(dot(dx, dx), dot(dy, dy)), 1e-8)), 0.0, atlasInfo.w);\n"
    "    vec4 base = fragColor;\n"
    "    if (useTextures != 0 && fragTile >= 0) {\n"
    "        float inset = 0.5 * exp2(ceil(lod));    // stay half a (mipmapped) pixel inside the tile\n"
    "        vec2  local = clamp(fract(fragUV) * atlasInfo.x, vec2(inset), vec2(atlasInfo.x - inset));\n"
    "        int   cols  = int(atlasInfo.y);\n"
    "        vec2  cell  = vec2(fragTile % cols, fragTile / cols);\n"
    "        vec4  tex   = textureLod(texture0, (cell * atlasInfo.x + local) / atlasInfo.z, lod);\n"
    "        base = vec4(tex.rgb * fragLight, fragColor.a);\n"
    "    }\n"
    "    vec4 c = base * colDiffuse;\n"
    "    float f = clamp((distance(fragPos, camPos) - fogRange.x) / max(fogRange.y - fogRange.x, 0.001), 0.0, 1.0);\n"
    "    finalColor = vec4(mix(c.rgb, fogColor, f), c.a);\n"
    "}\n";

bool Voxel_InitRenderer(void) {
    if (shader_ready) return true;
    shader = LoadShaderFromMemory(VS, FS);
    if (!IsShaderValid(shader)) { Log_Error("Voxel shader failed to compile"); return false; }
    loc_cam       = GetShaderLocation(shader, "camPos");
    loc_fog_color = GetShaderLocation(shader, "fogColor");
    loc_fog_range = GetShaderLocation(shader, "fogRange");
    loc_atlas     = GetShaderLocation(shader, "atlasInfo");
    loc_use_tex   = GetShaderLocation(shader, "useTextures");
    shader_ready  = true;
    Voxel_SetFog((Color){ 135, 190, 235, 255 }, 1e6f, 2e6f);   // no fog until the game sets some
    return true;
}

void Voxel_ShutdownRenderer(void) {
    if (shader_ready) UnloadShader(shader);
    shader_ready = false;
    atlas_ready  = false;
}

void Voxel_SetAtlas(Texture2D tex, int tile_px, int cols) {
    atlas = tex; atlas_tile_px = tile_px; atlas_cols = cols;
    atlas_ready = shader_ready && tex.id != 0;
    if (!shader_ready) return;
    float info[4] = { (float)tile_px, (float)cols, (float)tex.width, log2f((float)tile_px) };
    SetShaderValue(shader, loc_atlas, info, SHADER_UNIFORM_VEC4);
    SendUseTextures();
}

// Textures on or off, at once, without remeshing: off draws the plain material colours,
// which costs less on very weak graphics chips.
static void SendUseTextures(void) {
    int v = (textures_on && atlas_ready) ? 1 : 0;
    if (shader_ready) SetShaderValue(shader, loc_use_tex, &v, SHADER_UNIFORM_INT);
}

void Voxel_SetTexturesEnabled(bool on) { textures_on = on; SendUseTextures(); }
bool Voxel_TexturesEnabled(void)       { return textures_on; }

void Voxel_SetFog(Color c, float start, float end) {
    if (!shader_ready) return;
    float col[3]   = { c.r / 255.0f, c.g / 255.0f, c.b / 255.0f };
    float range[2] = { start, end };
    SetShaderValue(shader, loc_fog_color, col, SHADER_UNIFORM_VEC3);
    SetShaderValue(shader, loc_fog_range, range, SHADER_UNIFORM_VEC2);
}

void Voxel_SetCamera(Vector3 eye) {
    if (!shader_ready) return;
    float p[3] = { eye.x, eye.y, eye.z };
    SetShaderValue(shader, loc_cam, p, SHADER_UNIFORM_VEC3);
}

// Shrink to what was written, hand the arrays to a raylib Mesh, upload, and wrap in a Model
// that draws with the voxel shader and the atlas.
static Model MeshBuf_ToModel(MeshBuf *m) {
    Mesh mesh = { 0 };
    mesh.vertexCount   = m->count;
    mesh.triangleCount = m->count / 3;
    mesh.vertices  = MemRealloc(m->v,   m->count * 3 * sizeof(float));
    mesh.colors    = MemRealloc(m->col, m->count * 4);
    mesh.texcoords = MemRealloc(m->uv,  m->count * 2 * sizeof(float));
    mesh.normals   = MemRealloc(m->n,   m->count * 3 * sizeof(float));
    m->v = NULL; m->col = NULL; m->uv = NULL; m->n = NULL;
    UploadMesh(&mesh, false);
    Model model = LoadModelFromMesh(mesh);   // the model now owns the mesh memory
    if (shader_ready) model.materials[0].shader = shader;
    if (atlas_ready)  model.materials[0].maps[MATERIAL_MAP_DIFFUSE].texture = atlas;
    return model;
}

static void MeshBuf_Free(MeshBuf *m) {
    MemFree(m->v); MemFree(m->col); MemFree(m->uv); MemFree(m->n);
    m->v = NULL; m->col = NULL; m->uv = NULL; m->n = NULL;
}

// ---------- Meshing ----------

// Cube corners. Bit k of a cell's case index is set when corner k is solid.
// This order must match the one mc_table.h was generated with.
static const int CORNER[8][3] = {
    {0,0,0},{1,0,0},{1,1,0},{0,1,0},{0,0,1},{1,0,1},{1,1,1},{0,1,1}
};

// The table already winds every triangle to face from solid toward air, so no flipping here
static void emit_tri(MeshBuf *m, V3 a, V3 b, V3 c,
                     VoxelMaterial ma, VoxelMaterial mb, VoxelMaterial mc) {
    if (m->count + 3 > m->cap) return;

    V3 ab = { b.x - a.x, b.y - a.y, b.z - a.z };
    V3 ac = { c.x - a.x, c.y - a.y, c.z - a.z };
    V3 n  = { ab.y*ac.z - ab.z*ac.y, ab.z*ac.x - ab.x*ac.z, ab.x*ac.y - ab.y*ac.x };
    float len = sqrtf(n.x*n.x + n.y*n.y + n.z*n.z);
    if (len < 1e-8f) return;                       // degenerate sliver
    n.x /= len; n.y /= len; n.z /= len;

    // Bake simple lighting into the vertex colour
    float light = n.x*0.4f + n.y*0.8f + n.z*0.3f;
    if (light < 0.0f) light = 0.0f;
    float k = 0.35f + 0.65f * light;
    bool  top = n.y > 0.7f;                        // flat-ish, facing up

    // One texture per triangle: the shader can't blend tiles, so a triangle spanning two
    // materials takes the tile two of its corners agree on (else the first). The plain
    // colours still blend smoothly between the corners, for when textures are off.
    VoxelMaterial pick = (mb == mc) ? mb : ma;
        int tile = top ? Look(pick)->top_tile : Look(pick)->side_tile;

    V3            tri[3] = { a, b, c };
    VoxelMaterial mat[3] = { ma, mb, mc };
    for (int i = 0; i < 3; i++) {
                Color base = top ? Look(mat[i])->top : Look(mat[i])->side;
        Color lit = { (unsigned char)(base.r * k), (unsigned char)(base.g * k), (unsigned char)(base.b * k), 255 };
        put_vertex(m, tri[i], n, lit, k, tile);
    }
}

// Point on edge p0-p1 where density crosses zero
static V3 edge_point(V3 p0, V3 p1, float d0, float d1) {
    float t = d0 / (d0 - d1);
    return (V3){ p0.x + (p1.x - p0.x) * t,
                 p0.y + (p1.y - p0.y) * t,
                 p0.z + (p1.z - p0.z) * t };
}

// ---------- Cube blocks ----------

// One face of a cube: n is the outward normal, and u x v = n, so walking the corners
// (-u,-v) -> (+u,-v) -> (+u,+v) -> (-u,+v) winds counter-clockwise seen from outside.
typedef struct { int n[3], u[3], v[3]; } CubeFace;
static const CubeFace FACES[6] = {
    { { 1, 0, 0}, {0, 1, 0}, {0, 0, 1} },
    { {-1, 0, 0}, {0, 0, 1}, {0, 1, 0} },
    { { 0, 1, 0}, {0, 0, 1}, {1, 0, 0} },
    { { 0,-1, 0}, {1, 0, 0}, {0, 0, 1} },
    { { 0, 0, 1}, {1, 0, 0}, {0, 1, 0} },
    { { 0, 0,-1}, {0, 1, 0}, {1, 0, 0} },
};

// A solid cube voxel at a sample position. Outside this chunk's samples we cannot know,
// so we say no: the face is drawn, and at worst it is hidden inside a neighbouring block.
static bool is_cube_solid(const Chunk *c, int x, int y, int z) {
    if (x < 0 || y < 0 || z < 0 || x > CHUNK_N || y > CHUNK_N || z > CHUNK_N) return false;
    int i = IDX(x, y, z);
    return c->density[i] > 0.0f && Voxel_IsCube(c->material[i]);
}

// Draws the exposed faces of every cube voxel this chunk owns. A voxel is owned by the
// chunk where its local index is 0..CHUNK_N-1 (index CHUNK_N is the neighbour's copy).
// Faces against other cubes are skipped. Faces against terrain are kept: the terrain
// surface can sit a little below the cube's edge, and skipping would leave a crack.
static void emit_cubes(const Chunk *c, MeshBuf *m) {
    static const int SU[4] = { -1,  1, 1, -1 };
    static const int SV[4] = { -1, -1, 1,  1 };
    for (int z = 0; z < CHUNK_N; z++)
    for (int y = 0; y < CHUNK_N; y++)
    for (int x = 0; x < CHUNK_N; x++) {
        if (!is_cube_solid(c, x, y, z)) continue;
        VoxelMaterial mat = c->material[IDX(x, y, z)];
        for (int f = 0; f < 6; f++) {
            const CubeFace *F = &FACES[f];
            if (is_cube_solid(c, x + F->n[0], y + F->n[1], z + F->n[2])) continue;
            V3 q[4];
            for (int k = 0; k < 4; k++) {
                q[k].x = x + 0.5f * (F->n[0] + SU[k] * F->u[0] + SV[k] * F->v[0]);
                q[k].y = y + 0.5f * (F->n[1] + SU[k] * F->u[1] + SV[k] * F->v[1]);
                q[k].z = z + 0.5f * (F->n[2] + SU[k] * F->u[2] + SV[k] * F->v[2]);
            }
            emit_tri(m, q[0], q[1], q[2], mat, mat, mat);
            emit_tri(m, q[0], q[2], q[3], mat, mat, mat);
        }
    }
}

// ---------- Liquids ----------

#define GROUND_TOP     (VOXEL_SOLID / (VOXEL_SOLID - VOXEL_AIR))   // 0.375: where flat ground meets air
#define LIQUID_SURFACE 0.3f   // top of surface water, above its centre: must stay under GROUND_TOP
#define SHORE_REACH    0.5f   // the water top reaches this far over ground beside it (the ground hides the rest)

// What is at a sample, as far as liquids care. Outside this chunk's samples we can't know.
enum { L_AIR, L_LIQUID, L_SOLID, L_UNKNOWN };
static int liquid_kind(const Chunk *c, int x, int y, int z) {
    if (x < 0 || y < 0 || z < 0 || x > CHUNK_N || y > CHUNK_N || z > CHUNK_N) return L_UNKNOWN;
    int i = IDX(x, y, z);
    if (c->density[i] > 0.0f) return L_SOLID;
    return Voxel_IsLiquid(c->material[i]) ? L_LIQUID : L_AIR;
}

// One flat, level piece of water top from (x0, z0) to (x1, z1) at height h (x0 < x1, z0 < z1).
// Always counts 1; writes it only when building (m->v set) and there is room.
static int put_level(MeshBuf *m, float x0, float z0, float x1, float z1, float h, Color col) {
    if (!m->v || m->count + 6 > m->cap) return 1;
    V3 q[4] = { { x0, h, z0 }, { x0, h, z1 }, { x1, h, z1 }, { x1, h, z0 } };   // same order as a top face
    static const int ORDER[6] = { 0, 1, 2, 0, 2, 3 };
    V3 n = { 0.0f, 1.0f, 0.0f };
    for (int j = 0; j < 6; j++) put_vertex(m, q[ORDER[j]], n, col, 1.0f, -1);
    return 1;
}

// Strips of water top laid over the ground beside a surface water voxel, so the flat water
// meets the ground's 45-degree cut instead of stopping short of it. Each patch of ground is
// covered exactly once:
//  - a strip over ground along X stops short at an inner corner (water diagonally): the
//    strip along Z from that diagonal water covers that square instead;
//  - a strip over ground along Z takes the outer corners (ground on both sides).
static int emit_shore(const Chunk *c, MeshBuf *m, int x, int y, int z, Color col) {
    float h = y + LIQUID_SURFACE, R = SHORE_REACH;
    int faces = 0;
    for (int s = -1; s <= 1; s += 2) {
        if (liquid_kind(c, x + s, y, z) == L_SOLID) {                 // ground along X
            float a = x + s * 0.5f, b = x + s * (0.5f + R);
            float z0 = z - 0.5f, z1 = z + 0.5f;
            if (liquid_kind(c, x + s, y, z - 1) == L_LIQUID) z0 += R;  // inner corner: left to Z
            if (liquid_kind(c, x + s, y, z + 1) == L_LIQUID) z1 -= R;
            faces += put_level(m, fminf(a, b), z0, fmaxf(a, b), z1, h, col);
        }
        if (liquid_kind(c, x, y, z + s) == L_SOLID) {                 // ground along Z
            float a = z + s * 0.5f, b = z + s * (0.5f + R);
            float x0 = x - 0.5f, x1 = x + 0.5f;
            if (liquid_kind(c, x - 1, y, z) == L_SOLID && liquid_kind(c, x - 1, y, z + s) != L_LIQUID) x0 -= R;   // outer corner
            if (liquid_kind(c, x + 1, y, z) == L_SOLID && liquid_kind(c, x + 1, y, z + s) != L_LIQUID) x1 += R;
            faces += put_level(m, x0, fminf(a, b), x1, fmaxf(a, b), h, col);
        }
    }
    return faces;
}

// Faces of liquid voxels that touch open air. A face against an unknown neighbour (the next
// chunk) is left out: that chunk draws its own side. Writes into m, or only counts if m->v is NULL.
static int emit_liquid(const Chunk *c, MeshBuf *m) {
    static const int SU[4] = { -1,  1, 1, -1 };
    static const int SV[4] = { -1, -1, 1,  1 };
    int faces = 0;
    for (int z = 0; z < CHUNK_N; z++)
    for (int y = 0; y < CHUNK_N; y++)
    for (int x = 0; x < CHUNK_N; x++) {
        if (liquid_kind(c, x, y, z) != L_LIQUID) continue;
        VoxelMaterial mat = c->material[IDX(x, y, z)];
        bool surface = liquid_kind(c, x, y + 1, z) != L_LIQUID;   // nothing liquid above: lower its top
        for (int f = 0; f < 6; f++) {
            const CubeFace *F = &FACES[f];
            int kind = liquid_kind(c, x + F->n[0], y + F->n[1], z + F->n[2]);
            if (kind != L_AIR) continue;
            if (surface && F->n[1] > 0) faces += emit_shore(c, m, x, y, z, Look(mat)->top);   // reach over the ground
            faces++;
            if (!m->v) continue;
            if (m->count + 6 > m->cap) return faces;

            Color base = F->n[1] > 0 ? Look(mat)->top : Look(mat)->side;
            float k = F->n[1] > 0 ? 1.0f : 0.8f;
            V3 q[4];
            for (int j = 0; j < 4; j++) {
                q[j].x = x + 0.5f * (F->n[0] + SU[j] * F->u[0] + SV[j] * F->v[0]);
                q[j].y = y + 0.5f * (F->n[1] + SU[j] * F->u[1] + SV[j] * F->v[1]);
                q[j].z = z + 0.5f * (F->n[2] + SU[j] * F->u[2] + SV[j] * F->v[2]);
                if (surface && q[j].y > y) q[j].y = y + LIQUID_SURFACE;
            }
            static const int ORDER[6] = { 0, 1, 2, 0, 2, 3 };
            V3    n   = { (float)F->n[0], (float)F->n[1], (float)F->n[2] };
            Color lit = { (unsigned char)(base.r * k), (unsigned char)(base.g * k), (unsigned char)(base.b * k), base.a };
            for (int j = 0; j < 6; j++) put_vertex(m, q[ORDER[j]], n, lit, k, -1);   // liquids: plain colour
        }
    }
    return faces;
}

static void BuildLiquid(Chunk *c) {
    MeshBuf count = { 0 };
    int faces = emit_liquid(c, &count);                  // first pass: how much room?
    if (faces == 0) return;
    MeshBuf m = MeshBuf_Alloc(faces * 6);
    emit_liquid(c, &m);
    c->liquid = MeshBuf_ToModel(&m);
    c->has_liquid = true;
}

void Chunk_Init(Chunk *c, int cx, int cy, int cz) {
    memset(c, 0, sizeof(*c));
    c->cx = cx; c->cy = cy; c->cz = cz;
}

void Chunk_Fill(Chunk *c, DensityFn fn, void *user) {
    float ox = (float)(c->cx * CHUNK_N);
    float oy = (float)(c->cy * CHUNK_N);
    float oz = (float)(c->cz * CHUNK_N);
    for (int z = 0; z < CHUNK_S; z++)
        for (int y = 0; y < CHUNK_S; y++)
            for (int x = 0; x < CHUNK_S; x++) {
                int i = IDX(x, y, z);
                c->material[i] = 0;                // default if the game doesn't set one
                float d = fn(ox + x, oy + y, oz + z, user, &c->material[i]);
                c->density[i] = Voxel_ClampDensity(d);
            }
}

void Chunk_FillWith(Chunk *c, ChunkFillFn fill, void *user) {
    memset(c->material, 0, sizeof c->material);       // default if the game doesn't set one
    fill(c->cx * CHUNK_N, c->cy * CHUNK_N, c->cz * CHUNK_N, c->density, c->material, user);
    for (int i = 0; i < CHUNK_S * CHUNK_S * CHUNK_S; i++)
        c->density[i] = Voxel_ClampDensity(c->density[i]);
}

// True if this chunk can have no visible surface: every sample air, or every sample smooth
// solid. Checking costs a few microseconds; building a mesh for nothing costs far more.
static bool NothingToDraw(const Chunk *c) {
    int n = CHUNK_S * CHUNK_S * CHUNK_S, solid = 0;
    for (int i = 0; i < n; i++) {
        if (c->density[i] <= 0.0f) {
            if (Voxel_IsLiquid(c->material[i])) return false;   // water to draw
            continue;
        }
        if (Voxel_IsCube(c->material[i])) return false;   // cubes are drawn on their own
        solid++;
    }
    return solid == 0 || solid == n;
}

void Chunk_Remesh(Chunk *c) {
    palette_init();
    c->dirty = false;
    if (c->has_model)  { UnloadModel(c->model);  c->has_model = false; }
    if (c->has_liquid) { UnloadModel(c->liquid); c->has_liquid = false; }
    if (NothingToDraw(c)) return;                      // all sky or all rock: no mesh at all
    BuildLiquid(c);

    // Worst case: 6 faces of 2 triangles per cube voxel (more than marching's 5 per cell).
    // We shrink afterward.
    MeshBuf m = MeshBuf_Alloc(CHUNK_N * CHUNK_N * CHUNK_N * 6 * 6);

    for (int z = 0; z < CHUNK_N; z++)
    for (int y = 0; y < CHUNK_N; y++)
    for (int x = 0; x < CHUNK_N; x++) {
        // 1. Read the cell's 8 corners and build its case index (one bit per solid corner)
        float d8[8]; V3 p8[8]; VoxelMaterial m8[8];
        int cube = 0;
        for (int k = 0; k < 8; k++) {
            int gx = x + CORNER[k][0], gy = y + CORNER[k][1], gz = z + CORNER[k][2];
            int i  = IDX(gx, gy, gz);
            d8[k] = c->density[i];
            m8[k] = c->material[i];
                        if (d8[k] > 0.0f && Voxel_IsCube(m8[k])) d8[k] = VOXEL_CUBE_FIELD;    // air to the mesher: cubes are drawn separately
            p8[k] = (V3){ (float)gx, (float)gy, (float)gz };
            if (d8[k] > 0.0f) cube |= 1 << k;
        }
        if (cube == 0 || cube == 255) continue;    // all air or all solid: no surface

        // 2. The table lists this case's triangles as edge numbers, ended by -1.
        //    Each vertex sits where density crosses zero on that edge, and takes the
        //    material of the edge's SOLID corner: that is what you are looking at.
        const signed char *tri = MC_TRI[cube];
        for (int t = 0; tri[t] != -1; t += 3) {
            V3 v[3]; VoxelMaterial vm[3];
            for (int j = 0; j < 3; j++) {
                int a = MC_EDGE[(int)tri[t + j]][0], b = MC_EDGE[(int)tri[t + j]][1];
                v[j]  = edge_point(p8[a], p8[b], d8[a], d8[b]);
                vm[j] = d8[a] > 0.0f ? m8[a] : m8[b];
            }
            emit_tri(&m, v[0], v[1], v[2], vm[0], vm[1], vm[2]);
        }
    }

    emit_cubes(c, &m);

    if (m.count == 0) { MeshBuf_Free(&m); return; }
    c->model = MeshBuf_ToModel(&m);
    c->has_model = true;
}

void Chunk_Draw(const Chunk *c) {
    if (!c->has_model) return;
    Vector3 origin = { (float)(c->cx * CHUNK_N), (float)(c->cy * CHUNK_N), (float)(c->cz * CHUNK_N) };
    DrawModel(c->model, origin, 1.0f, light);
}

void Chunk_DrawLiquid(const Chunk *c) {
    if (!c->has_liquid) return;
    Vector3 origin = { (float)(c->cx * CHUNK_N), (float)(c->cy * CHUNK_N), (float)(c->cz * CHUNK_N) };
    DrawModel(c->liquid, origin, 1.0f, light);
}

void Chunk_Free(Chunk *c) {
    if (c->has_model)  { UnloadModel(c->model);  c->has_model = false; }
    if (c->has_liquid) { UnloadModel(c->liquid); c->has_liquid = false; }
}

// Convert a world voxel coordinate to this chunk's local index. False if outside.
static bool local_index(const Chunk *c, int wx, int wy, int wz, int *out) {
    int lx = wx - c->cx * CHUNK_N;
    int ly = wy - c->cy * CHUNK_N;
    int lz = wz - c->cz * CHUNK_N;
    if (lx < 0 || lx > CHUNK_N || ly < 0 || ly > CHUNK_N || lz < 0 || lz > CHUNK_N)
        return false;
    *out = IDX(lx, ly, lz);
    return true;
}

bool Chunk_SetVoxel(Chunk *c, int wx, int wy, int wz, float density, VoxelMaterial mat) {
    int i;
    if (!local_index(c, wx, wy, wz, &i)) return false;
    density = Voxel_ClampDensity(density);
    if (c->density[i] == density && c->material[i] == mat) return false;   // nothing to do
    c->density[i]  = density;
    c->material[i] = mat;
    c->edited = true;
    c->dirty  = true;
    return true;
}

bool Chunk_GetVoxel(const Chunk *c, int wx, int wy, int wz, float *density, VoxelMaterial *mat) {
    int i;
    if (!local_index(c, wx, wy, wz, &i)) return false;
    if (density) *density = c->density[i];
    if (mat)     *mat     = c->material[i];
    return true;
}

bool Chunk_Sample(const Chunk *c, float wx, float wy, float wz, float *out) {
    int ix = (int)floorf(wx - (float)(c->cx * CHUNK_N) + 0.5f);
    int iy = (int)floorf(wy - (float)(c->cy * CHUNK_N) + 0.5f);
    int iz = (int)floorf(wz - (float)(c->cz * CHUNK_N) + 0.5f);
    if (ix < 0 || ix > CHUNK_N || iy < 0 || iy > CHUNK_N || iz < 0 || iz > CHUNK_N)
        return false;
    *out = c->density[IDX(ix, iy, iz)];
    return true;
}
