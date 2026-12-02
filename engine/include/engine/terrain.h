#ifndef ENGINE_TERRAIN_H
#define ENGINE_TERRAIN_H
#include <stdbool.h>
#include <raylib.h>
#include "engine/savefile.h"

// Heightmap terrain: a square grid of heights, for big open landscapes.
//
// The grid has (cells + 1) x (cells + 1) height samples, 'spacing' metres apart. The terrain
// starts at world (0, 0) and runs to (cells * spacing) along +X and +Z. Every sample also
// has four layer weights (the "splat map"), which blend up to four ground looks: grass where
// layer 0 is strong, rock where layer 2 is, and so on.
//
// It is drawn in tiles of TERRAIN_TILE cells. Far tiles use fewer triangles (level of
// detail), and each tile has a short skirt hanging below its edges, so the seams between
// a near tile and a coarser far one never show gaps.
//
//   Terrain_Create        a flat terrain (every height 0, all layer 0)
//   Terrain_HeightAt      the ground height under a world point (smooth between samples)
//   Terrain_Raycast       where a ray first meets the ground (mouse picking, line of sight)
//   Terrain_ApplyBrush    raise, lower, smooth, flatten, roughen or paint a round area
//   Terrain_BeginEdit/EndEdit   wrap a brush stroke; EndEdit returns an undo record
//   Terrain_Save/Load     its own file (JSON + raw data), or a section inside any SaveFile
//
// Edits mark the tiles they touch; Terrain_Draw rebuilds those before drawing.
// Everything except Terrain_Draw (and the mesh work it does) runs without a window, so a
// server or a tool can load a terrain and ask it for heights.

#define TERRAIN_TILE       32     // cells per tile side
#define TERRAIN_LAYERS     4
#define TERRAIN_MIN_CELLS  64
#define TERRAIN_MAX_CELLS  2048

typedef struct Terrain Terrain;          // opaque: the engine owns it

// ---------- Life ----------

// 'cells' is rounded up to a multiple of TERRAIN_TILE and kept within the limits above.
Terrain *Terrain_Create(int cells, float spacing);
void     Terrain_Free(Terrain *t);
Terrain *Terrain_Clone(const Terrain *t);       // heights, splat and layer settings (not meshes)

int      Terrain_Cells(const Terrain *t);
float    Terrain_Spacing(const Terrain *t);
float    Terrain_Size(const Terrain *t);                 // metres per side
Vector3  Terrain_Center(const Terrain *t);               // middle of the grid, on the ground

// ---------- Asking about the ground ----------

float    Terrain_HeightAt(const Terrain *t, float x, float z);   // outside: the nearest edge
Vector3  Terrain_NormalAt(const Terrain *t, float x, float z);   // the ground's up direction
bool     Terrain_Contains(const Terrain *t, float x, float z);
// First point where the ray meets the ground within max_dist metres; false if none.
bool     Terrain_Raycast(const Terrain *t, Ray ray, float max_dist, Vector3 *hit);

// ---------- Samples (for tools and generators) ----------

float    Terrain_GetSample(const Terrain *t, int ix, int iz);    // 0 outside the grid
void     Terrain_SetSample(Terrain *t, int ix, int iz, float h);
// Layer weights 0..255 for layers 0..3 in r, g, b, a. They always add up to 255.
Color    Terrain_GetSplat(const Terrain *t, int ix, int iz);
void     Terrain_SetSplat(Terrain *t, int ix, int iz, Color weights);   // rescaled to 255

// Heights from a picture: black = min_h, white = max_h, stretched over the whole terrain.
void     Terrain_ImportHeights(Terrain *t, Image heightmap, float min_h, float max_h);

// ---------- Brushes ----------

typedef enum {
    TERRAIN_BRUSH_RAISE,
    TERRAIN_BRUSH_LOWER,
    TERRAIN_BRUSH_SMOOTH,
    TERRAIN_BRUSH_FLATTEN,     // pulls toward target_height
    TERRAIN_BRUSH_NOISE,       // roughens with deterministic noise
    TERRAIN_BRUSH_PAINT,       // adds 'layer' to the splat map
    TERRAIN_BRUSH_COUNT
} TerrainBrushOp;

typedef struct {
    TerrainBrushOp op;
    Vector2 center;            // world x, z
    float   radius;            // metres
    float   strength;          // raise/lower: metres per second at the centre; others: 0..~10
    float   falloff;           // 0 = hard edge, 1 = fades all the way from the centre
    float   target_height;     // FLATTEN
    int     layer;             // PAINT: 0..TERRAIN_LAYERS-1
} TerrainBrush;

// One frame of brushing; dt scales the strength, so a held brush works the same at any FPS.
void     Terrain_ApplyBrush(Terrain *t, const TerrainBrush *b, float dt);
// How strongly a brush reaches a point 'dist' metres from its centre (0..1).
float    Terrain_BrushWeight(const TerrainBrush *b, float dist);

// ---------- Undo ----------

// Everything changed between BeginEdit and EndEdit becomes one undo record (only the
// rectangle that changed is kept). EndEdit returns NULL if nothing changed.
typedef struct TerrainUndo TerrainUndo;

void         Terrain_BeginEdit(Terrain *t);
TerrainUndo *Terrain_EndEdit(Terrain *t);
void         Terrain_Undo(Terrain *t, const TerrainUndo *u);   // back to before the edit
void         Terrain_Redo(Terrain *t, const TerrainUndo *u);   // forward to after it
int          Terrain_UndoBytes(const TerrainUndo *u);          // memory it holds
void         Terrain_FreeUndo(TerrainUndo *u);

// ---------- Look ----------

// A layer's look: a texture repeated every 1/tiling metres, times a tint. With no texture
// (id 0) the layer is a plain colour. The terrain does not own the texture: unload it
// yourself after Terrain_Free.
void     Terrain_SetLayer(Terrain *t, int layer, Texture2D tex, Color tint, float tiling);
Color    Terrain_LayerTint(const Terrain *t, int layer);
float    Terrain_LayerTiling(const Terrain *t, int layer);
void     Terrain_SetLayerTint(Terrain *t, int layer, Color tint);

// Sun direction (the way the light travels), sun and ambient colours, and distance fog
// (density 0 = none). Shared by every terrain.
void     Terrain_SetLighting(Vector3 sun_dir, Color sun, Color ambient);
void     Terrain_SetFog(Color color, float density);

// ---------- Drawing ----------

// Draw inside BeginMode3D. 'eye' picks each tile's level of detail.
void     Terrain_Draw(Terrain *t, Vector3 eye);
void     Terrain_SetWireframe(bool on);
int      Terrain_TilesDrawn(void);          // by the last Terrain_Draw
void     Terrain_UnloadShared(void);        // the shader; call before CloseWindow

// ---------- Saving ----------

// Inside any SaveFile: sections "TRRN" (heights), "TSPL" (splat map) and "TLAY" (layer
// tints and tiling).
bool     Terrain_Write(const Terrain *t, SaveFile *sf);
Terrain *Terrain_Read(const SaveFile *sf);                  // NULL if missing or damaged

// Its own file: Terrain_Save writes 'path' (e.g. "terrain/main.terrain") as a JSON
// description, and the two big arrays as raw files next to it, named after the file without
// its extension:
//
//   {
//     "format": 2,
//     "cells": 512,                       samples per side = cells + 1
//     "spacing": 1,                       metres between samples
//     "layers": [ { "tint": [96, 140, 70, 255], "tiling": 0.25 }, ... ],   layers 0..3
//     "heights": "main.heights.raw",      file name, in the same folder as the JSON
//     "heights_type": "f32le",
//     "splat": "main.splat.raw",
//     "splat_type": "rgba8"
//   }
//
//   heights: (cells+1)^2 little-endian float32 heights, row by row (index = iz * n + ix).
//   splat:   (cells+1)^2 samples of 4 bytes, layer 0..3 weights, same order.
//
// The raw files are written first and the JSON last, each through "<file>.tmp" and a rename.
// Terrain_Load reads that JSON form (checking every size against the files), and also the
// older binary form (a SaveFile holding the sections above), so old .terrain files still
// open; the next Terrain_Save turns them into JSON.
bool     Terrain_Save(const Terrain *t, const char *path);
Terrain *Terrain_Load(const char *path);                    // NULL if missing or damaged

#endif
