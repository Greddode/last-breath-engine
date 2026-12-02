#ifndef ENGINE_NOISE_H
#define ENGINE_NOISE_H
#include <stdint.h>

// Deterministic noise: the same inputs and seed give the same answer on every machine.
void     Noise_SetSeed(uint32_t seed);   // a different seed gives a different world
uint32_t Noise_Seed(void);
float    Noise_Value3(float x, float y, float z);              // range -1..1
float    Noise_Fbm3(float x, float y, float z, int octaves);   // layered, range -1..1
#endif
