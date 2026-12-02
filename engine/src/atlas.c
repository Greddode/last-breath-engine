#include "engine/atlas.h"
#include "engine/log.h"
#include <rlgl.h>
#include <string.h>

static bool PowerOfTwo(int v) { return v > 0 && (v & (v - 1)) == 0; }

bool Atlas_Create(Atlas *a, int tile_px, int cols) {
    memset(a, 0, sizeof *a);
    if (!PowerOfTwo(tile_px) || !PowerOfTwo(cols)) {
        Log_Error("Atlas: tile size and columns must be powers of two (%d, %d)", tile_px, cols);
        return false;
    }
    a->tile_px = tile_px;
    a->cols    = cols;
    a->image   = GenImageColor(tile_px * cols, tile_px * cols, BLANK);
    return a->image.data != NULL;
}

Rectangle Atlas_TileRect(const Atlas *a, int tile) {
    return (Rectangle){ (float)((tile % a->cols) * a->tile_px), (float)((tile / a->cols) * a->tile_px),
                        (float)a->tile_px, (float)a->tile_px };
}

// Set every pixel of a tile to transparent (drawing blends, so it can't clear by itself)
static void ClearTile(Atlas *a, int tile) {
    Rectangle r = Atlas_TileRect(a, tile);
    Color *px = (Color *)a->image.data;
    for (int y = 0; y < a->tile_px; y++)
        memset(&px[((int)r.y + y) * a->image.width + (int)r.x], 0, sizeof(Color) * (size_t)a->tile_px);
}

void Atlas_Put(Atlas *a, int tile, Image picture) {
    if (tile < 0 || tile >= a->cols * a->cols || !picture.data) return;
    Image copy = ImageCopy(picture);
    ImageFormat(&copy, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8);
    if (copy.width != a->tile_px || copy.height != a->tile_px)
        ImageResizeNN(&copy, a->tile_px, a->tile_px);            // keep hard pixel edges
    ClearTile(a, tile);

    // Copy the picture into its tile one row at a time. Both images are RGBA
    // (4 bytes per pixel) and the picture is exactly one tile, so a straight copy works.
    Rectangle r = Atlas_TileRect(a, tile);
    Color *dst = (Color *)a->image.data;
    const Color *src = (const Color *)copy.data;
    for (int y = 0; y < a->tile_px; y++)
        memcpy(&dst[((int)r.y + y) * a->image.width + (int)r.x],
               &src[y * a->tile_px],
               sizeof(Color) * (size_t)a->tile_px);
    UnloadImage(copy);
}

bool Atlas_PutFile(Atlas *a, int tile, const char *path) {
    if (!FileExists(path)) return false;
    Image img = LoadImage(path);
    if (!img.data) { Log_Error("Atlas: could not read %s", path); return false; }
    Atlas_Put(a, tile, img);
    UnloadImage(img);
    return true;
}

Image Atlas_Get(const Atlas *a, int tile) {
    return ImageFromImage(a->image, Atlas_TileRect(a, tile));
}

void Atlas_Upload(Atlas *a, bool mipmaps) {
    if (a->uploaded) UnloadTexture(a->texture);
    a->texture  = LoadTextureFromImage(a->image);
    a->uploaded = a->texture.id != 0;
    if (!a->uploaded) return;
    if (mipmaps) {
        GenTextureMipmaps(&a->texture);
        // Close up: sharp pixels. Far away: smooth averages between mipmap levels.
        rlTextureParameters(a->texture.id, RL_TEXTURE_MAG_FILTER, RL_TEXTURE_FILTER_NEAREST);
        rlTextureParameters(a->texture.id, RL_TEXTURE_MIN_FILTER, RL_TEXTURE_FILTER_MIP_LINEAR);
    } else {
        SetTextureFilter(a->texture, TEXTURE_FILTER_POINT);
    }
}

void Atlas_DrawTile(const Atlas *a, int tile, Rectangle dest, Color tint) {
    if (!a->uploaded) return;
    DrawTexturePro(a->texture, Atlas_TileRect(a, tile), dest, (Vector2){ 0, 0 }, 0.0f, tint);
}

void Atlas_Free(Atlas *a) {
    if (a->uploaded) UnloadTexture(a->texture);
    if (a->image.data) UnloadImage(a->image);
    memset(a, 0, sizeof *a);
}
