#include "engine/paint.h"
#include <math.h>
#include <stdbool.h>
#include <stdlib.h>

static Color *Px(const Image *img) { return (Color *)img->data; }

Image Paint_New(int size) {
    Image img = GenImageColor(size, size, BLANK);
    return img;
}

uint32_t Paint_Hash(int x, int y, uint32_t seed) {
    uint32_t h = seed * 0x9E3779B1u ^ (uint32_t)x * 0x85EBCA6Bu ^ (uint32_t)y * 0xC2B2AE35u;
    h ^= h >> 15; h *= 0x2C1B3C6Du;
    h ^= h >> 12; h *= 0x297A2D39u;
    h ^= h >> 15;
    return h;
}

void Paint_Pixel(Image *img, int x, int y, Color c) {
    if (x < 0 || y < 0 || x >= img->width || y >= img->height) return;
    Px(img)[y * img->width + x] = c;
}

Color Paint_Get(const Image *img, int x, int y) {
    if (x < 0 || y < 0 || x >= img->width || y >= img->height) return BLANK;
    return Px(img)[y * img->width + x];
}

void Paint_Fill(Image *img, Color c) {
    for (int i = 0; i < img->width * img->height; i++) Px(img)[i] = c;
}

void Paint_Rect(Image *img, int x, int y, int w, int h, Color c) {
    for (int j = y; j < y + h; j++)
        for (int i = x; i < x + w; i++) Paint_Pixel(img, i, j, c);
}

void Paint_Line(Image *img, int x0, int y0, int x1, int y1, Color c) {
    int dx = abs(x1 - x0), dy = -abs(y1 - y0);          // Bresenham: every pixel the line touches
    int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        Paint_Pixel(img, x0, y0, c);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

void Paint_Disc(Image *img, float cx, float cy, float r, Color c) {
    for (int y = (int)floorf(cy - r); y <= (int)ceilf(cy + r); y++)
        for (int x = (int)floorf(cx - r); x <= (int)ceilf(cx + r); x++) {
            float dx = x + 0.5f - cx, dy = y + 0.5f - cy;
            if (dx * dx + dy * dy <= r * r) Paint_Pixel(img, x, y, c);
        }
}

static unsigned char Clamp255(int v) { return (unsigned char)(v < 0 ? 0 : v > 255 ? 255 : v); }

Color Paint_Shade(Color c, float k) {
    return (Color){ Clamp255((int)(c.r * k)), Clamp255((int)(c.g * k)), Clamp255((int)(c.b * k)), c.a };
}

void Paint_Noise(Image *img, int amount, uint32_t seed) {
    for (int y = 0; y < img->height; y++)
        for (int x = 0; x < img->width; x++) {
            Color *p = &Px(img)[y * img->width + x];
            if (p->a == 0) continue;
            int d = (int)(Paint_Hash(x, y, seed) % (uint32_t)(2 * amount + 1)) - amount;
            p->r = Clamp255(p->r + d); p->g = Clamp255(p->g + d); p->b = Clamp255(p->b + d);
        }
}

void Paint_Speckle(Image *img, Color c, float chance, uint32_t seed) {
    uint32_t limit = (uint32_t)(chance * 65536.0f);
    for (int y = 0; y < img->height; y++)
        for (int x = 0; x < img->width; x++)
            if ((Paint_Hash(x, y, seed) & 0xFFFF) < limit) Paint_Pixel(img, x, y, c);
}

void Paint_Clumps(Image *img, Color c, int count, int size, uint32_t seed) {
    for (int k = 0; k < count; k++) {
        uint32_t h = Paint_Hash(k, 7, seed);
        int cx = (int)(h % (uint32_t)img->width), cy = (int)((h >> 8) % (uint32_t)img->height);
        for (int j = 0; j < size * size; j++) {             // a few pixels around the centre
            uint32_t g = Paint_Hash(k, j + 100, seed);
            int x = cx + (int)(g % (uint32_t)size) - size / 2;
            int y = cy + (int)((g >> 8) % (uint32_t)size) - size / 2;
            if ((g >> 16) % 3 == 0) continue;               // ragged edges
            Paint_Pixel(img, (x + img->width) % img->width, (y + img->height) % img->height, c);   // wraps: tiles seamlessly
        }
    }
}

void Paint_Outline(Image *img, Color c) {
    Image copy = ImageCopy(*img);
    for (int y = 0; y < img->height; y++)
        for (int x = 0; x < img->width; x++) {
            if (Paint_Get(&copy, x, y).a != 0) continue;
            bool edge = Paint_Get(&copy, x + 1, y).a || Paint_Get(&copy, x - 1, y).a ||
                        Paint_Get(&copy, x, y + 1).a || Paint_Get(&copy, x, y - 1).a;
            if (edge) Paint_Pixel(img, x, y, c);
        }
    UnloadImage(copy);
}
