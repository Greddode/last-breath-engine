#ifndef ENGINE_ECS_H
#define ENGINE_ECS_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "engine/reflect.h"

// The ECS: the engine's object model. Everything in a world, from the player to a rock to
// a scene's folders, is an ENTITY (just a handle) with COMPONENTS (plain structs) on it.
// Systems are loops over the entities that have a given set of components.
//
// Storage: one sparse set per component type. Each type keeps its components packed
// together in one array (and a matching array of their entities), plus a paged index from
// entity to position. Add, remove and get are O(1); looping over a type walks packed
// memory. A loop over several types walks the smallest one and checks the others.
//
// Entities are 22-bit slot + 10-bit generation. When an entity is destroyed its slot is
// reused with a new generation, so an old handle simply stops being alive: it can never
// reach the new occupant. ENTITY_NULL (0) is never a live entity, so zeroed memory is a
// safe "no entity".
//
// Component types are registered at run time from a reflection TypeInfo (reflect.h), so
// the engine, the game, the editor and later Lua scripts can all add types, and the editor
// can show and save any component without knowing it. A new component starts as the
// type's default value.
//
// Structural changes (create, destroy, add, remove) are fine in a normal loop with
// World_Query, which runs backwards so removing the CURRENT entity's components is safe.
// Inside World_QueryParallel they are not: use World_QueueDestroy there.

typedef uint32_t Entity;
typedef uint16_t ComponentId;

#define ENTITY_NULL          0u
#define ENTITY_INDEX_BITS    22
#define ENTITY_MAX           ((1u << ENTITY_INDEX_BITS) - 1)     // about 4 million at once
#define COMPONENT_NONE       ((ComponentId)0xFFFF)
#define COMPONENT_MAX        1024
#define QUERY_MAX_TERMS      8

static inline uint32_t Entity_Index(Entity e)      { return e & ENTITY_MAX; }
static inline uint32_t Entity_Generation(Entity e) { return e >> ENTITY_INDEX_BITS; }

typedef struct World World;                // opaque

// ---------- Worlds and entities ----------

World   *World_Create(void);
void     World_Destroy(World *w);
void     World_Clear(World *w);            // every entity gone; component types stay registered
World   *World_Clone(const World *w);      // same entities (same handles) and components

Entity   World_CreateEntity(World *w);     // ENTITY_NULL if the world is full
void     World_DestroyEntity(World *w, Entity e);   // removes all its components
bool     World_IsAlive(const World *w, Entity e);
uint32_t World_EntityCount(const World *w);
// Every live entity: for (uint32_t i = 0; i < World_SlotCount(w); i++) { Entity e = World_EntityInSlot(w, i); if (e) ... }
uint32_t World_SlotCount(const World *w);
Entity   World_EntityInSlot(const World *w, uint32_t slot);    // ENTITY_NULL if that slot is free

// ---------- Component types ----------

// Registering a type that is already registered (same name) returns its existing id.
ComponentId      World_RegisterComponent(World *w, const TypeInfo *type);
ComponentId      World_FindComponent(const World *w, const char *type_name);   // COMPONENT_NONE if not
const TypeInfo  *World_ComponentType(const World *w, ComponentId id);
int              World_ComponentTypeCount(const World *w);          // ids are 0 .. count-1
// Gives a registered component type a new description (same name). With the same layout
// only the description changes; otherwise every component's data is carried over field by
// field (by name), new fields starting from the type's defaults. Entity fields keep their
// values. Used when a game library is rebuilt with changed component structs.
bool             World_RetypeComponent(World *w, ComponentId id, const TypeInfo *type);
// Each component type whose name now has a newer description (Reflect_Own) is retyped.
void             World_UpdateTypes(World *w);

// ---------- Components ----------

void  *World_AddRaw(World *w, Entity e, ComponentId id);      // the existing one if it has it
void  *World_GetRaw(const World *w, Entity e, ComponentId id); // NULL if it has none
bool   World_Has(const World *w, Entity e, ComponentId id);
void   World_Remove(World *w, Entity e, ComponentId id);
uint32_t World_ComponentCount(const World *w, ComponentId id); // entities that have it
// The component ids an entity has, up to max of them; returns how many it has in all.
int    World_EntityComponents(const World *w, Entity e, ComponentId *out, int max);

#define World_Add(w, e, T, id) ((T *)World_AddRaw((w), (e), (id)))
#define World_Get(w, e, T, id) ((T *)World_GetRaw((w), (e), (id)))

// ---------- Queries ----------

// for (Query q = World_Query(w, ids, 2); Query_Next(&q); ) {
//     Position *p = q.data[0]; Velocity *v = q.data[1]; ... q.entity ...
// }
typedef struct {
    World      *world;
    ComponentId ids[QUERY_MAX_TERMS];
    int         count;
    int         driver;        // which term's set is walked (the smallest)
    int64_t     pos;           // position in the driver's packed array (counts down)
    Entity      entity;        // the current entity
    void       *data[QUERY_MAX_TERMS];   // its components, in the order of ids
} Query;

Query World_Query(World *w, const ComponentId *ids, int count);
bool  Query_Next(Query *q);

// The same loop spread over the job system (jobs.h); returns when every entity is done.
// fn may change the components it is given, nothing else in the world.
typedef void (*QueryFn)(Entity e, void **data, void *user, int thread);
void  World_QueryParallel(World *w, const ComponentId *ids, int count, QueryFn fn, void *user);

// ---------- Deferred changes ----------

void World_QueueDestroy(World *w, Entity e);   // thread-safe; done by World_Flush
void World_Flush(World *w);                    // once per frame, outside loops

#endif
