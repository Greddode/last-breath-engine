#ifndef ENGINE_ECS_H
#define ENGINE_ECS_H
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "engine/component_ids.h"

typedef uint32_t Entity;
typedef uint64_t ComponentMask;

#define MAX_ENTITIES 4096
#define ENTITY_NULL  0xFFFFFFFFu

typedef struct World World;   // opaque: games can't poke at internals

World   *World_Create(void);
void     World_Destroy(World *w);
void     World_Clear(World *w);   // destroys every entity; registered components stay registered
Entity   World_CreateEntity(World *w);
void     World_DestroyEntity(World *w, Entity e);
bool     World_IsAlive(const World *w, Entity e);
uint32_t World_EntityCount(const World *w);

void  World_RegisterComponent(World *w, uint32_t id, size_t size);
void *World_AddRaw(World *w, Entity e, uint32_t id);
void *World_GetRaw(World *w, Entity e, uint32_t id);
bool  World_Has(const World *w, Entity e, uint32_t id);
void  World_Remove(World *w, Entity e, uint32_t id);

// Typed wrappers so game code has no casts
#define World_Add(w, e, T, id) ((T *)World_AddRaw((w), (e), (id)))
#define World_Get(w, e, T, id) ((T *)World_GetRaw((w), (e), (id)))

#define MASK(id) ((ComponentMask)1 << (id))

bool     World_Matches(const World *w, Entity e, ComponentMask required);
uint32_t World_IdLimit(const World *w);   // one past the highest ID ever used

// Loops every live entity that has ALL the required components
#define World_ForEach(w, e, required) \
    for (Entity e = 0; e < World_IdLimit(w); e++) \
        if (World_Matches((w), e, (required)))

void World_QueueDestroy(World *w, Entity e);   // safe to call inside a loop
void World_Flush(World *w);                    // call once per frame, outside loops

#endif