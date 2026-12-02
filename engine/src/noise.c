#include "engine/noise.h"
#include <math.h>

static uint32_t seed;       // 0 = the original world, before seeds existed
static uint32_t seed_mix;   // the seed, scrambled so nearby seeds give unrelated worlds

void     Noise_SetSeed(uint32_t s) { seed = s; seed_mix = s * 0x9E3779B1u; }
uint32_t Noise_Seed(void)          { return seed; }

static float hash3(int x, int y, int z) {
    unsigned int h = (unsigned int)x * 374761393u
                   + (unsigned int)y * 668265263u
                   + (unsigned int)z * 2147483647u
                   + seed_mix;
    h = (h ^ (h >> 13)) * 1274126177u;
    h ^= h >> 16;
    return (float)(h & 0xFFFFFF) / 16777215.0f * 2.0f - 1.0f;
}

static float lerp(float a, float b, float t) { return a + (b - a) * t; }
static float smooth(float t) { return t * t * (3.0f - 2.0f * t); }

float Noise_Value3(float x, float y, float z) {
    int xi = (int)floorf(x), yi = (int)floorf(y), zi = (int)floorf(z);
    float fx = smooth(x - xi), fy = smooth(y - yi), fz = smooth(z - zi);

    float c000 = hash3(xi,   yi,   zi),   c100 = hash3(xi+1, yi,   zi);
    float c010 = hash3(xi,   yi+1, zi),   c110 = hash3(xi+1, yi+1, zi);
    float c001 = hash3(xi,   yi,   zi+1), c101 = hash3(xi+1, yi,   zi+1);
    float c011 = hash3(xi,   yi+1, zi+1), c111 = hash3(xi+1, yi+1, zi+1);

    float x00 = lerp(c000, c100, fx), x10 = lerp(c010, c110, fx);
    float x01 = lerp(c001, c101, fx), x11 = lerp(c011, c111, fx);
    return lerp(lerp(x00, x10, fy), lerp(x01, x11, fy), fz);
}

float Noise_Fbm3(float x, float y, float z, int octaves) {
    float sum = 0.0f, amp = 1.0f, total = 0.0f;
    for (int i = 0; i < octaves; i++) {
        sum   += Noise_Value3(x, y, z) * amp;
        total += amp;
        x *= 2.0f; y *= 2.0f; z *= 2.0f;
        amp *= 0.5f;
    }
    return sum / total;
}
