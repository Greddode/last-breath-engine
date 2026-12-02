#ifndef ENGINE_ATLAS_H
#define ENGINE_ATLAS_H
#include <stdbool.h>
#include <raylib.h>

// A texture atlas: many small square pictures ("tiles") packed in a grid on one texture, so
// the whole world can be drawn with one texture bound. Tile 0 is the top-left corner,
// numbered left to right, then down.
//
//   Atlas_Create   a blank (transparent) atlas in memory
//   Atlas_Put      copy a picture into a tile (resized if it isn't tile_px square)
//   Atlas_PutFile  the same, from a PNG on disk; false if the file isn't there
//   Atlas_Upload   send it to the GPU (after this, Atlas_Put has no effect until re-uploaded)
//
// Tiles are a power of two in size and the atlas is cols x cols tiles, so each mipmap level
// averages pixels of ONE tile only, down to one pixel per tile: no colour bleeds between tiles.

typedef struct {
    Image     image;        // the CPU copy (kept so pictures can be read back)
    Texture2D texture;
    int       tile_px;      // pixels per tile side (a power of two)
    int       cols;         // tiles per row and per column
    bool      uploaded;
} Atlas;

bool      Atlas_Create(Atlas *a, int tile_px, int cols);
void      Atlas_Put(Atlas *a, int tile, Image picture);
bool      Atlas_PutFile(Atlas *a, int tile, const char *path);
Image     Atlas_Get(const Atlas *a, int tile);                 // a copy: UnloadImage it after
void      Atlas_Upload(Atlas *a, bool mipmaps);                // mipmaps: for the 3D world
Rectangle Atlas_TileRect(const Atlas *a, int tile);            // in atlas pixels
void      Atlas_DrawTile(const Atlas *a, int tile, Rectangle dest, Color tint);   // 2D, for UI
void      Atlas_Free(Atlas *a);

#endif
