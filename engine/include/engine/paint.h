#ifndef ENGINE_PAINT_H
#define ENGINE_PAINT_H
#include <stdint.h>
#include <raylib.h>

// Small helpers for painting pixel art into an Image in code: block textures and item icons
// made at startup, so the game runs with no picture files at all. Every helper writes pixels
// directly (no blending) and ignores anything outside the image. The image must be
// PIXELFORMAT_UNCOMPRESSED_R8G8B8A8 (Paint_New makes one).
//
// "Random" helpers take a seed and always give the same picture for the same seed.

Image Paint_New(int size);                                   // size x size, transparent
void  Paint_Fill(Image *img, Color c);
void  Paint_Pixel(Image *img, int x, int y, Color c);
Color Paint_Get(const Image *img, int x, int y);             // BLANK outside
void  Paint_Rect(Image *img, int x, int y, int w, int h, Color c);
void  Paint_Line(Image *img, int x0, int y0, int x1, int y1, Color c);
void  Paint_Disc(Image *img, float cx, float cy, float r, Color c);

// Each pixel's brightness moves up or down by up to 'amount' (0..255): a grainy surface
void  Paint_Noise(Image *img, int amount, uint32_t seed);
// Roughly chance x pixels become c
void  Paint_Speckle(Image *img, Color c, float chance, uint32_t seed);
// 'count' small irregular clumps of colour c, about 'size' pixels across
void  Paint_Clumps(Image *img, Color c, int count, int size, uint32_t seed);
// Dark edge around every non-transparent shape (makes icons readable on any background)
void  Paint_Outline(Image *img, Color c);

Color Paint_Shade(Color c, float k);                         // k < 1 darker, > 1 lighter
uint32_t Paint_Hash(int x, int y, uint32_t seed);            // a repeatable random number

#endif
