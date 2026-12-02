#ifndef ENGINE_SCENE_RENDER_H
#define ENGINE_SCENE_RENDER_H
#include <stdbool.h>
#include <raylib.h>
#include "engine/ecs.h"

// Drawing and picking a scene's models (scene.h): every entity with a Model and a
// WorldTransform, drawn from a cache that loads each model file once.
//
// MODEL CACHE. Model paths in CModel are relative to the cache's root (the project folder).
// Each path is loaded the first time it is asked for and kept until the cache is destroyed.
// A missing or unreadable file gives a shared placeholder (a 1 m cube) and is logged once
// per path; it is tried again if the file appears or changes (ModelCache_ReloadChanged).
//
// gpu = false never touches the GPU, for tools and tests that have no window: no models
// are loaded (ModelCache_Get returns NULL), only their bounds are known, read from the
// file where that needs no GL (.gltf, .glb: the POSITION accessors' min/max placed by the
// nodes; .obj: its vertices), otherwise a 1 m cube.
//
// Bounds, picking and drawing all use the entity's WorldTransform, so call
// Scene_UpdateTransforms after moving things.

typedef struct ModelCache ModelCache;

ModelCache  *ModelCache_Create(const char *root, bool gpu);   // root is copied
void         ModelCache_Destroy(ModelCache *c);              // unloads every model
// Loads once. "" or NULL -> NULL; missing/bad file -> the placeholder cube. Always NULL
// when gpu = false. The pointer stays valid until the cache is destroyed (a reload
// changes the Model it points at, not the pointer).
const Model *ModelCache_Get(ModelCache *c, const char *path);
// Local-space bounds (the model's own transform included); a 1 m cube centred on the
// origin for "", missing and bad files.
BoundingBox  ModelCache_Bounds(ModelCache *c, const char *path);
// Reloads every file whose modification time changed since it was loaded (including
// missing files that now exist). Cheap enough to call every second or so.
void         ModelCache_ReloadChanged(ModelCache *c);
int          ModelCache_Count(const ModelCache *c);          // paths in the cache

// Draws every entity with Model + WorldTransform in its tint (a Model with path "" is
// not drawn). Call between BeginMode3D and EndMode3D. Does nothing when gpu = false.
void        Scene_Draw(const World *w, ModelCache *c);
// World-space AABB of an entity: the 8 corners of its model's local bounds put through
// its world matrix. Entities without a Model: a 0.5 m box centred on their world position.
BoundingBox Scene_EntityBounds(const World *w, ModelCache *c, Entity e);
// The nearest entity (with a WorldTransform) the ray hits, or ENTITY_NULL. World AABBs
// are tested first; when the model is loaded on the GPU side the hit is refined against
// its meshes' triangles, so a ray through an empty corner of the box misses. Entities
// without a Model are picked by their 0.5 m box. A ray that starts inside a box hits it
// where it leaves, so something in front still wins over a big thing around the camera.
// The direction need not be normalized; *out_dist (may be NULL) gets the hit distance in
// metres from the ray's start (0 when nothing is hit).
Entity      Scene_Pick(const World *w, ModelCache *c, Ray ray, float *out_dist);

#endif
