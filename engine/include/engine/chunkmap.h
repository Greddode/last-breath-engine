#ifndef ENGINE_CHUNKMAP_H
#define ENGINE_CHUNKMAP_H
#include <stdint.h>
#include "engine/voxel.h"

#define CHUNKMAP_MAX          1024       // chunks loaded at once
#define CHUNKMAP_LOOKUP       4096       // slots in the coordinate -> chunk table (a power of two)
#define CHUNKMAP_EDITS_START  65536      // first size of the edit table (slots; a power of two)
#define CHUNKMAP_EDITS_LIMIT  (1 << 22)  // the table never grows past this (about 3 million edits)

// One changed voxel. The edit map keeps only the LATEST value per voxel,
// so the result never depends on the order edits arrived in.
typedef struct {
    int32_t       x, y, z;
    float         density;
    VoxelMaterial material;
    bool          used;      // false = empty table slot
} VoxelEdit;

typedef struct {
    Chunk      *slots[CHUNKMAP_MAX];
    int         count;
    Chunk      *lookup[CHUNKMAP_LOOKUP];   // loaded chunks by coordinates (hash table, NULL = empty)
    Chunk      *last;                      // the chunk found last time: asked for again and again
    DensityFn   fn;
    ChunkFillFn fill;                      // optional fast path for whole chunks (NULL = use fn)
    void       *user;
    int         radius;      // load radius sideways, in chunks
    int         vradius;     // load radius up and down, in chunks
    int         min_cy, max_cy;   // the world's vertical extent, in chunks (inclusive)
    VoxelEdit  *edits;       // hash table of every voxel the players changed
    int         edit_count;
    int         edit_cap;    // slots in the table (doubles when 75% full)
    int         drawn;       // chunks drawn by the last ChunkMap_Draw (the rest were out of view)
} ChunkMap;

// Chunks load in a short cylinder around the player: 'radius' chunks sideways, 'vradius' up
// and down, never outside min_cy..max_cy. 'fill' may be NULL.
void   ChunkMap_Init(ChunkMap *m, DensityFn fn, ChunkFillFn fill, void *user,
                     int radius, int vradius, int min_cy, int max_cy);
void   ChunkMap_Update(ChunkMap *m, float px, float py, float pz);   // call once per frame
Chunk *ChunkMap_Get(ChunkMap *m, int cx, int cy, int cz);
bool   ChunkMap_Sample(ChunkMap *m, float x, float y, float z, float *out);
// Draw the chunks the camera can see (inside BeginMode3D). Also tells the voxel shader where
// the eye is, for fog. 'drawn' says how many were drawn last time.
void   ChunkMap_Draw(ChunkMap *m, Camera3D cam);
void   ChunkMap_DrawLiquids(const ChunkMap *m, Camera3D cam);   // last in the 3D pass: see-through, no depth writes
void   ChunkMap_Free(ChunkMap *m);

// Set one voxel. Recorded in the edit map (so unloaded chunks get it when they load)
// and applied to every loaded chunk that contains it. False only if the map is full.
bool   ChunkMap_SetVoxel(ChunkMap *m, int x, int y, int z, float density, VoxelMaterial mat);
// Read one voxel anywhere, loaded or not: edit map, then loaded chunk, then the generator.
void   ChunkMap_GetVoxel(ChunkMap *m, int x, int y, int z, float *density, VoxelMaterial *mat);

// Walk the edit map (for late-join sync and saving)
int    ChunkMap_EditCount(const ChunkMap *m);
int    ChunkMap_EditCapacity(const ChunkMap *m);
bool   ChunkMap_EditAt(const ChunkMap *m, int slot, VoxelEdit *out);   // false = empty slot

#endif
