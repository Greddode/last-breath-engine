#include "engine/ecs.h"
#include "cJSON.h"
#include "engine/jobs.h"
#include "engine/log.h"
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

// ECS v2: one sparse set per component type (see ecs.h).
//
//   sparse   paged index: entity slot -> position + 1 in the packed arrays (0 = none).
//            Pages of 4096 slots are made only when an entity in that range gets this
//            component, so a type few entities have costs little memory.
//   dense    the entities that have it, packed
//   data     their components, packed in the same order
//
// Removing swaps the last element into the hole, so the arrays stay packed.

#define PAGE_BITS   12
#define PAGE_SIZE   (1u << PAGE_BITS)
#define PAGE_MASK   (PAGE_SIZE - 1)
#define PAGE_COUNT  ((ENTITY_MAX >> PAGE_BITS) + 1)
#define GEN_MASK    ((1u << (32 - ENTITY_INDEX_BITS)) - 1)

typedef struct {
    const TypeInfo *type;
    uint32_t        size;             // bytes per component (at least 1)
    uint32_t      **pages;            // PAGE_COUNT pointers, made on first use
    Entity         *dense;
    unsigned char  *data;
    uint32_t        count, cap;
} Pool;

struct World {
    Entity   *slots;                  // the live handle in each slot, 0 when free
    uint16_t *gens;                   // generation the slot's next occupant gets
    uint32_t  slot_count, slot_cap;   // slot 0 is never used: handle 0 is ENTITY_NULL
    uint32_t *free_slots;
    uint32_t  free_count, free_cap;
    uint32_t  alive;

    Pool     *pools;
    int       pool_count, pool_cap;

    Entity     *pending;              // World_QueueDestroy
    uint32_t    pending_count, pending_cap;
    atomic_flag pending_lock;
};

static bool grow(void **p, uint32_t *cap, uint32_t need, size_t elem) {
    if (need <= *cap) return true;
    uint32_t n = *cap ? *cap : 64;
    while (n < need) n *= 2;
    void *q = realloc(*p, (size_t)n * elem);
    if (!q) return false;
    *p = q;
    *cap = n;
    return true;
}

// ---------- Pools ----------

static uint32_t *sparse_slot(const Pool *p, uint32_t index) {
    uint32_t *page = p->pages ? p->pages[index >> PAGE_BITS] : NULL;
    return page ? &page[index & PAGE_MASK] : NULL;
}

static uint32_t *sparse_slot_make(Pool *p, uint32_t index) {
    if (!p->pages) {
        p->pages = calloc(PAGE_COUNT, sizeof *p->pages);
        if (!p->pages) return NULL;
    }
    uint32_t **page = &p->pages[index >> PAGE_BITS];
    if (!*page) {
        *page = calloc(PAGE_SIZE, sizeof **page);
        if (!*page) return NULL;
    }
    return &(*page)[index & PAGE_MASK];
}

// Position + 1 of e in the pool, 0 if it has none (a stale handle has none either)
static uint32_t pool_find(const Pool *p, Entity e) {
    uint32_t *s = sparse_slot(p, Entity_Index(e));
    if (!s || !*s) return 0;
    return p->dense[*s - 1] == e ? *s : 0;
}

static void *pool_add(Pool *p, Entity e) {
    uint32_t at = pool_find(p, e);
    if (at) return p->data + (size_t)(at - 1) * p->size;
    uint32_t *s = sparse_slot_make(p, Entity_Index(e));
    if (!s) return NULL;
    uint32_t dcap = p->cap;
    if (!grow((void **)&p->dense, &dcap, p->count + 1, sizeof *p->dense)) return NULL;
    uint32_t ccap = p->cap;
    if (!grow((void **)&p->data, &ccap, p->count + 1, p->size)) return NULL;
    p->cap = dcap < ccap ? dcap : ccap;
    uint32_t i = p->count++;
    p->dense[i] = e;
    *s = i + 1;
    void *c = p->data + (size_t)i * p->size;
    if (p->type->size) Reflect_SetDefaults(p->type, c);
    else memset(c, 0, p->size);
    return c;
}

static void pool_remove(Pool *p, Entity e) {
    uint32_t at = pool_find(p, e);
    if (!at) return;
    uint32_t i = at - 1, last = p->count - 1;
    if (i != last) {
        Entity moved = p->dense[last];
        p->dense[i] = moved;
        memcpy(p->data + (size_t)i * p->size, p->data + (size_t)last * p->size, p->size);
        *sparse_slot(p, Entity_Index(moved)) = i + 1;
    }
    *sparse_slot(p, Entity_Index(e)) = 0;
    p->count--;
}

static void pool_clear(Pool *p) {
    if (p->pages) for (uint32_t i = 0; i < PAGE_COUNT; i++) { free(p->pages[i]); p->pages[i] = NULL; }
    p->count = 0;
}

static void pool_free(Pool *p) {
    pool_clear(p);
    free(p->pages);
    free(p->dense);
    free(p->data);
    memset(p, 0, sizeof *p);
}

static bool pool_copy(Pool *dst, const Pool *src) {
    *dst = (Pool){ .type = src->type, .size = src->size };
    if (src->count == 0) return true;
    dst->cap = src->count;
    dst->count = src->count;
    dst->dense = malloc((size_t)dst->cap * sizeof *dst->dense);
    dst->data  = malloc((size_t)dst->cap * dst->size);
    dst->pages = calloc(PAGE_COUNT, sizeof *dst->pages);
    if (!dst->dense || !dst->data || !dst->pages) return false;
    memcpy(dst->dense, src->dense, (size_t)src->count * sizeof *src->dense);
    memcpy(dst->data, src->data, (size_t)src->count * src->size);
    for (uint32_t i = 0; i < PAGE_COUNT; i++) {
        if (!src->pages[i]) continue;
        dst->pages[i] = malloc(PAGE_SIZE * sizeof **dst->pages);
        if (!dst->pages[i]) return false;
        memcpy(dst->pages[i], src->pages[i], PAGE_SIZE * sizeof **dst->pages);
    }
    return true;
}

static Pool *pool_of(const World *w, ComponentId id) {
    return id < w->pool_count ? &w->pools[id] : NULL;
}

// ---------- Worlds ----------

World *World_Create(void) {
    World *w = calloc(1, sizeof *w);
    if (!w) return NULL;
    atomic_flag_clear(&w->pending_lock);
    w->slot_count = 1;                       // slot 0 is reserved for ENTITY_NULL
    if (!grow((void **)&w->slots, &w->slot_cap, 1, sizeof *w->slots)) { free(w); return NULL; }
    uint32_t gcap = 0;
    if (!grow((void **)&w->gens, &gcap, w->slot_cap, sizeof *w->gens)) { free(w->slots); free(w); return NULL; }
    w->slots[0] = ENTITY_NULL;
    w->gens[0] = 0;
    return w;
}

void World_Destroy(World *w) {
    if (!w) return;
    for (int i = 0; i < w->pool_count; i++) pool_free(&w->pools[i]);
    free(w->pools);
    free(w->slots);
    free(w->gens);
    free(w->free_slots);
    free(w->pending);
    free(w);
}

void World_Clear(World *w) {
    for (int i = 0; i < w->pool_count; i++) pool_clear(&w->pools[i]);
    // Generations carry on, so handles from before the clear never come back to life
    w->free_count = 0;
    for (uint32_t i = w->slot_count; i-- > 1;) {
        if (w->slots[i]) w->gens[i] = (uint16_t)((w->gens[i] + 1) & GEN_MASK);
        w->slots[i] = ENTITY_NULL;
        if (!grow((void **)&w->free_slots, &w->free_cap, w->free_count + 1, sizeof *w->free_slots)) break;
        w->free_slots[w->free_count++] = i;
    }
    w->alive = 0;
    w->pending_count = 0;
}

World *World_Clone(const World *src) {
    World *w = calloc(1, sizeof *w);
    if (!w) return NULL;
    atomic_flag_clear(&w->pending_lock);
    w->slot_count = w->slot_cap = src->slot_count;
    w->free_count = w->free_cap = src->free_count;
    w->alive = src->alive;
    w->slots = malloc((size_t)w->slot_cap * sizeof *w->slots);
    w->gens  = malloc((size_t)w->slot_cap * sizeof *w->gens);
    w->free_slots = malloc((size_t)(w->free_cap ? w->free_cap : 1) * sizeof *w->free_slots);
    w->pools = calloc((size_t)(src->pool_count ? src->pool_count : 1), sizeof *w->pools);
    if (!w->slots || !w->gens || !w->free_slots || !w->pools) { World_Destroy(w); return NULL; }
    memcpy(w->slots, src->slots, (size_t)src->slot_count * sizeof *w->slots);
    memcpy(w->gens, src->gens, (size_t)src->slot_count * sizeof *w->gens);
    if (src->free_count) memcpy(w->free_slots, src->free_slots, (size_t)src->free_count * sizeof *w->free_slots);
    w->pool_cap = src->pool_count ? src->pool_count : 1;
    for (int i = 0; i < src->pool_count; i++) {
        w->pool_count = i + 1;
        if (!pool_copy(&w->pools[i], &src->pools[i])) { World_Destroy(w); return NULL; }
    }
    return w;
}

// ---------- Entities ----------

Entity World_CreateEntity(World *w) {
    uint32_t index;
    if (w->free_count > 0) {
        index = w->free_slots[--w->free_count];
    } else {
        if (w->slot_count > ENTITY_MAX) {
            Log_Error("World full (%u entities)", ENTITY_MAX);
            return ENTITY_NULL;
        }
        uint32_t cap = w->slot_cap;
        if (!grow((void **)&w->slots, &cap, w->slot_count + 1, sizeof *w->slots)) return ENTITY_NULL;
        uint32_t gcap = w->slot_cap;
        if (!grow((void **)&w->gens, &gcap, cap, sizeof *w->gens)) return ENTITY_NULL;
        w->slot_cap = cap;
        index = w->slot_count++;
        w->gens[index] = 0;
    }
    Entity e = ((uint32_t)w->gens[index] << ENTITY_INDEX_BITS) | index;
    w->slots[index] = e;
    w->alive++;
    return e;
}

bool World_IsAlive(const World *w, Entity e) {
    uint32_t i = Entity_Index(e);
    return e != ENTITY_NULL && i < w->slot_count && w->slots[i] == e;
}

void World_DestroyEntity(World *w, Entity e) {
    if (!World_IsAlive(w, e)) return;
    for (int i = 0; i < w->pool_count; i++) pool_remove(&w->pools[i], e);
    uint32_t index = Entity_Index(e);
    w->slots[index] = ENTITY_NULL;
    w->gens[index] = (uint16_t)((w->gens[index] + 1) & GEN_MASK);
    if (grow((void **)&w->free_slots, &w->free_cap, w->free_count + 1, sizeof *w->free_slots))
        w->free_slots[w->free_count++] = index;           // (if this fails the slot is just never reused)
    w->alive--;
}

uint32_t World_EntityCount(const World *w) { return w->alive; }
uint32_t World_SlotCount(const World *w)   { return w->slot_count; }

Entity World_EntityInSlot(const World *w, uint32_t slot) {
    return slot < w->slot_count ? w->slots[slot] : ENTITY_NULL;
}

// ---------- Component types ----------

ComponentId World_FindComponent(const World *w, const char *name) {
    if (!name) return COMPONENT_NONE;
    for (int i = 0; i < w->pool_count; i++)
        if (strcmp(w->pools[i].type->name, name) == 0) return (ComponentId)i;
    return COMPONENT_NONE;
}

ComponentId World_RegisterComponent(World *w, const TypeInfo *type) {
    if (!type || !type->name) { Log_Error("World_RegisterComponent: no type"); return COMPONENT_NONE; }
    ComponentId found = World_FindComponent(w, type->name);
    if (found != COMPONENT_NONE) {
        if (w->pools[found].type->size != type->size)
            Log_Error("Component %s registered twice with different sizes", type->name);
        return found;
    }
    if (w->pool_count >= COMPONENT_MAX) { Log_Error("Too many component types (%d)", COMPONENT_MAX); return COMPONENT_NONE; }
    if (w->pool_count == w->pool_cap) {
        int n = w->pool_cap ? w->pool_cap * 2 : 32;
        Pool *p = realloc(w->pools, (size_t)n * sizeof *p);
        if (!p) return COMPONENT_NONE;
        w->pools = p;
        w->pool_cap = n;
    }
    Reflect_Register(type);                  // so the editor and bindings can find it by name
    w->pools[w->pool_count] = (Pool){ .type = type, .size = type->size ? type->size : 1 };
    return (ComponentId)w->pool_count++;
}

bool World_RetypeComponent(World *w, ComponentId id, const TypeInfo *type) {
    Pool *p = pool_of(w, id);
    if (!p || !type) return false;
    if (p->type == type) return true;
    if (Reflect_SameLayout(p->type, type)) { p->type = type; return true; }
    // A new layout: each component goes through its fields by name (kept where the name
    // and kind still match; new fields start from the defaults)
    uint32_t size = type->size ? type->size : 1;
    unsigned char *data = malloc((size_t)(p->cap ? p->cap : 1) * size);
    if (!data) return false;
    for (uint32_t i = 0; i < p->count; i++) {
        void *dst = data + (size_t)i * size;
        Reflect_SetDefaults(type, dst);
        cJSON *json = Reflect_ToJSON(p->type, p->data + (size_t)i * p->size, NULL, NULL);
        if (json) Reflect_FromJSON(type, dst, json, NULL, NULL);
        cJSON_Delete(json);
    }
    free(p->data);
    p->data = data;
    p->size = size;
    p->type = type;
    return true;
}

void World_UpdateTypes(World *w) {
    for (int i = 0; i < w->pool_count; i++) {
        const TypeInfo *newest = Reflect_Find(w->pools[i].type->name);
        if (newest && newest != w->pools[i].type) World_RetypeComponent(w, (ComponentId)i, newest);
    }
}

const TypeInfo *World_ComponentType(const World *w, ComponentId id) {
    const Pool *p = pool_of(w, id);
    return p ? p->type : NULL;
}

int World_ComponentTypeCount(const World *w) { return w->pool_count; }

// ---------- Components ----------

void *World_AddRaw(World *w, Entity e, ComponentId id) {
    Pool *p = pool_of(w, id);
    if (!p || !World_IsAlive(w, e)) {
        Log_Error("World_Add: %s entity or unknown component %u", World_IsAlive(w, e) ? "live" : "dead", (unsigned)id);
        return NULL;
    }
    return pool_add(p, e);
}

void *World_GetRaw(const World *w, Entity e, ComponentId id) {
    const Pool *p = pool_of(w, id);
    if (!p) return NULL;
    uint32_t at = pool_find(p, e);
    return at ? p->data + (size_t)(at - 1) * p->size : NULL;
}

bool World_Has(const World *w, Entity e, ComponentId id) {
    const Pool *p = pool_of(w, id);
    return p && pool_find(p, e) != 0;
}

void World_Remove(World *w, Entity e, ComponentId id) {
    Pool *p = pool_of(w, id);
    if (p) pool_remove(p, e);
}

uint32_t World_ComponentCount(const World *w, ComponentId id) {
    const Pool *p = pool_of(w, id);
    return p ? p->count : 0;
}

int World_EntityComponents(const World *w, Entity e, ComponentId *out, int max) {
    int n = 0;
    if (!World_IsAlive(w, e)) return 0;
    for (int i = 0; i < w->pool_count; i++) {
        if (!pool_find(&w->pools[i], e)) continue;
        if (n < max && out) out[n] = (ComponentId)i;
        n++;
    }
    return n;
}

// ---------- Queries ----------

Query World_Query(World *w, const ComponentId *ids, int count) {
    Query q = { .world = w, .count = count, .pos = 0, .driver = -1 };
    if (count < 1 || count > QUERY_MAX_TERMS) { q.count = 0; return q; }
    uint32_t best = UINT32_MAX;
    for (int i = 0; i < count; i++) {
        q.ids[i] = ids[i];
        const Pool *p = pool_of(w, ids[i]);
        if (!p) { q.driver = -1; q.count = 0; return q; }     // an unknown type: nothing matches
        if (p->count < best) { best = p->count; q.driver = i; }
    }
    q.pos = best;                                              // Query_Next steps down first
    return q;
}

// Fills q->data for the entity at 'pos' in the driver's set; false if it lacks a component
static bool gather(const World *w, const ComponentId *ids, int count, int driver, uint32_t pos,
                   Entity *out_e, void **data) {
    const Pool *d = &w->pools[ids[driver]];
    Entity e = d->dense[pos];
    for (int i = 0; i < count; i++) {
        if (i == driver) { data[i] = d->data + (size_t)pos * d->size; continue; }
        const Pool *p = &w->pools[ids[i]];
        uint32_t at = pool_find(p, e);
        if (!at) return false;
        data[i] = p->data + (size_t)(at - 1) * p->size;
    }
    *out_e = e;
    return true;
}

bool Query_Next(Query *q) {
    if (q->count == 0 || q->driver < 0) return false;
    const Pool *d = &q->world->pools[q->ids[q->driver]];
    // Removals during the loop can shrink the set below where we are
    if (q->pos > (int64_t)d->count) q->pos = d->count;
    while (--q->pos >= 0) {
        if (gather(q->world, q->ids, q->count, q->driver, (uint32_t)q->pos, &q->entity, q->data)) return true;
    }
    q->entity = ENTITY_NULL;
    return false;
}

typedef struct {
    const World *w;
    const ComponentId *ids;
    int count, driver;
    QueryFn fn;
    void *user;
} ParallelQuery;

static void parallel_batch(void *data, int begin, int end, int thread) {
    const ParallelQuery *pq = data;
    void *comps[QUERY_MAX_TERMS];
    Entity e;
    for (int i = begin; i < end; i++)
        if (gather(pq->w, pq->ids, pq->count, pq->driver, (uint32_t)i, &e, comps)) pq->fn(e, comps, pq->user, thread);
}

void World_QueryParallel(World *w, const ComponentId *ids, int count, QueryFn fn, void *user) {
    Query q = World_Query(w, ids, count);
    if (q.count == 0 || q.driver < 0 || q.pos == 0) return;
    ParallelQuery pq = { w, q.ids, q.count, q.driver, fn, user };
    Jobs_ParallelFor((int)q.pos, 256, parallel_batch, &pq);
}

// ---------- Deferred changes ----------

void World_QueueDestroy(World *w, Entity e) {
    while (atomic_flag_test_and_set_explicit(&w->pending_lock, memory_order_acquire)) { /* spin: held for a moment */ }
    if (grow((void **)&w->pending, &w->pending_cap, w->pending_count + 1, sizeof *w->pending))
        w->pending[w->pending_count++] = e;
    else
        Log_Error("World_QueueDestroy: out of memory");
    atomic_flag_clear_explicit(&w->pending_lock, memory_order_release);
}

void World_Flush(World *w) {
    for (uint32_t i = 0; i < w->pending_count; i++) World_DestroyEntity(w, w->pending[i]);
    w->pending_count = 0;
}
