#ifndef ENGINE_SCENE_H
#define ENGINE_SCENE_H
#include <stdbool.h>
#include <raylib.h>
#include "engine/ecs.h"

// Scenes: the tree of named, placed things in a world, built on the ECS.
//
// A scene entity has four core components:
//   Name            what the editor's Scene panel calls it
//   Transform       position, rotation and scale relative to its parent
//   WorldTransform  where that puts it in the world (worked out by Scene_UpdateTransforms)
//   Hierarchy       its parent, first child and siblings (a linked tree, children in order)
// plus whatever else the game gives it. Model (a model file to draw) is also defined
// here, since every game needs one.
//
// A scene FILE is JSON: a list of entities, each with a local id and its components by
// type name, written field by field through reflection. Entity references inside
// components are written as those ids, so a file loads into any world, next to anything
// already there. Component types the loading world does not know are skipped (logged).

// C types carry a C prefix (raylib already has a Transform); in files and in the editor
// they are called Name, Transform, WorldTransform, Hierarchy and Model.
typedef struct { char text[64]; } CName;
typedef struct { Vector3 position; Quaternion rotation; Vector3 scale; } CTransform;
typedef struct { Matrix matrix; } CWorldTransform;
typedef struct { Entity parent, first_child, next_sibling, prev_sibling; } CHierarchy;
typedef struct { char path[128]; Color tint; } CModel;

extern const TypeInfo CNameType, CTransformType, CWorldTransformType, CHierarchyType, CModelType;

typedef struct {
    ComponentId name, transform, world_transform, hierarchy, model;
} SceneIds;

// Registers the core types in a world (harmless if already there) and returns their ids.
SceneIds Scene_Register(World *w);

// ---------- Building the tree ----------

// A new entity with the four core components, as the last child of 'parent' (or a root).
Entity Scene_Create(World *w, const char *name, Entity parent);
// Moves 'child' under 'parent' (ENTITY_NULL = make it a root), as the last child or
// before 'before'. keep_world: it stays where it is in the world (its local transform is
// recomputed); otherwise its local transform is kept and it moves with its new parent.
// Refuses to put an entity under itself or its own descendant.
bool   Scene_SetParent(World *w, Entity child, Entity parent, Entity before, bool keep_world);
void   Scene_DestroyTree(World *w, Entity root);        // it and everything under it

Entity Scene_Parent(const World *w, Entity e);
Entity Scene_FirstChild(const World *w, Entity e);
Entity Scene_NextSibling(const World *w, Entity e);
bool   Scene_IsAncestor(const World *w, Entity ancestor, Entity e);
// Root entities in order: Scene_FirstRoot, then Scene_NextSibling.
Entity Scene_FirstRoot(const World *w);
const char *Scene_Name(const World *w, Entity e);       // "" if it has none
void   Scene_SetName(World *w, Entity e, const char *name);

// ---------- Transforms ----------

Matrix Scene_LocalMatrix(const CTransform *t);
void   Scene_UpdateTransforms(World *w);                 // every WorldTransform, parents first
Matrix Scene_WorldMatrix(const World *w, Entity e);      // works it out now (no cache needed)
Vector3 Scene_WorldPosition(const World *w, Entity e);
void   Scene_SetWorldPosition(World *w, Entity e, Vector3 p);

// ---------- Files and copies ----------

struct cJSON;
// The given entities and everything under them (or the whole world with roots = NULL).
struct cJSON *Scene_ToJSON(const World *w, const Entity *roots, int root_count);
// Creates what the JSON describes; its roots go under 'parent'. Writes up to max of the new
// root entities to out_roots (may be NULL) and returns how many roots there were.
int    Scene_FromJSON(World *w, const struct cJSON *json, Entity parent, Entity *out_roots, int max);
bool   Scene_Save(const World *w, const char *path);
bool   Scene_Load(World *w, const char *path);           // adds the file's entities to w

#endif
