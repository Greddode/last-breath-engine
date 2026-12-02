#include "engine/ecs.h"
#include "engine/log.h"
#include <stdlib.h>
#include <string.h>

typedef struct {
    void  *data;   // MAX_ENTITIES slots, each `size` bytes
    size_t size;
} Pool;

struct World {
    Pool          pools[MAX_COMPONENTS]; 
    ComponentMask masks[MAX_ENTITIES];
    bool          alive[MAX_ENTITIES];
    Entity        free_list[MAX_ENTITIES];
    uint32_t      free_count;   // how many recycled IDs are waiting
    uint32_t      next_id;      // never-used IDs start here
    uint32_t      alive_count;
    Entity pending[MAX_ENTITIES];
    uint32_t pending_count;
};

World *World_Create(void) {
    return calloc(1, sizeof(World));   // calloc zeroes everything
}

void World_Destroy(World *w) {
    for (int i = 0; i < MAX_COMPONENTS; i++) free(w->pools[i].data);
    free(w);
}

void World_Clear(World *w) {
    // Component pools keep their memory: a slot is only ever read while its mask bit is on,
    // and World_Add zeroes a slot before handing it out.
    memset(w->masks, 0, sizeof w->masks);
    memset(w->alive, 0, sizeof w->alive);
    w->free_count    = 0;
    w->next_id       = 0;
    w->alive_count   = 0;
    w->pending_count = 0;
}

Entity World_CreateEntity(World *w) {
    Entity e;
    if (w->free_count > 0) {
        e = w->free_list[--w->free_count];   // reuse a dead ID
    } else if (w->next_id < MAX_ENTITIES) {
        e = w->next_id++;                    // brand new ID
    } else {
        Log_Error("World full (%d entities)", MAX_ENTITIES);
        return ENTITY_NULL;
    }
    w->alive[e] = true;
    w->masks[e] = 0;
    w->alive_count++;
    return e;
}

void World_DestroyEntity(World *w, Entity e) {
    if (!World_IsAlive(w, e)) return;
    w->alive[e] = false;
    w->masks[e] = 0;
    w->free_list[w->free_count++] = e;
    w->alive_count--;
}

bool World_IsAlive(const World *w, Entity e) {
    return e < MAX_ENTITIES && w->alive[e];
}

uint32_t World_EntityCount(const World *w) {
    return w->alive_count;
}

void World_RegisterComponent(World *w, uint32_t id, size_t size) {
    if (id >= MAX_COMPONENTS || size == 0) {
        Log_Error("Bad component registration (id=%u)", id);
        return;
    }
    if (w->pools[id].data) {
        Log_Error("Component %u already registered", id);
        return;
    }
    w->pools[id].data = calloc(MAX_ENTITIES, size);
    w->pools[id].size = size;
}

static void *slot(World *w, Entity e, uint32_t id) {
    return (char *)w->pools[id].data + (size_t)e * w->pools[id].size;
}

void *World_AddRaw(World *w, Entity e, uint32_t id) {
    if (!World_IsAlive(w, e) || id >= MAX_COMPONENTS || !w->pools[id].data) {
        Log_Error("Add failed (entity %u, component %u)", e, id);
        return NULL;
    }
    memset(slot(w, e, id), 0, w->pools[id].size);   // start clean
    w->masks[e] |= ((ComponentMask)1 << id);
    return slot(w, e, id);
}

bool World_Has(const World *w, Entity e, uint32_t id) {
    return World_IsAlive(w, e) && id < MAX_COMPONENTS
        && (w->masks[e] & ((ComponentMask)1 << id));
}

void *World_GetRaw(World *w, Entity e, uint32_t id) {
    if (!World_Has(w, e, id)) return NULL;
    return slot(w, e, id);
}

void World_Remove(World *w, Entity e, uint32_t id) {
    if (!World_Has(w, e, id)) return;
    w->masks[e] &= ~((ComponentMask)1 << id);
}

bool World_Matches(const World *w, Entity e, ComponentMask required) {
    return w->alive[e] && (w->masks[e] & required) == required;
}

uint32_t World_IdLimit(const World *w) {
    return w->next_id;
}

void World_QueueDestroy(World *w, Entity e) {
    if (!World_IsAlive(w, e)) return;
    if (w->pending_count >= MAX_ENTITIES) {
        Log_Error("Destroy queue full");
        return;
    }
    w->pending[w->pending_count++] = e;
}

void World_Flush(World *w) {
    for (uint32_t i = 0; i < w->pending_count; i++) {
        World_DestroyEntity(w, w->pending[i]);   // already ignores dead entities
    }
    w->pending_count = 0;
}