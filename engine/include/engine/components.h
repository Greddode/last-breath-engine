#ifndef ENGINE_COMPONENTS_H
#define ENGINE_COMPONENTS_H

typedef struct { float x, y, z; } Vec3;
typedef struct { float x, y, z, w; } Quat;

typedef struct {
    Vec3 position;
    Quat rotation;
    Vec3 scale;
} CTransform;

#endif