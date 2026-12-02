// PLACEHOLDER while ECS v2 is written (docs/plans/foundations-and-scenes.md, F1.4):
// the new API with no storage behind it, so the rest of the engine builds.
#include "engine/ecs.h"
#include <stdlib.h>

struct World { int unused; };
World   *World_Create(void) { return calloc(1, sizeof(World)); }
void     World_Destroy(World *w) { free(w); }
void     World_Clear(World *w) { (void)w; }
World   *World_Clone(const World *w) { (void)w; return World_Create(); }
Entity   World_CreateEntity(World *w) { (void)w; return ENTITY_NULL; }
void     World_DestroyEntity(World *w, Entity e) { (void)w; (void)e; }
bool     World_IsAlive(const World *w, Entity e) { (void)w; (void)e; return false; }
uint32_t World_EntityCount(const World *w) { (void)w; return 0; }
uint32_t World_SlotCount(const World *w) { (void)w; return 0; }
Entity   World_EntityInSlot(const World *w, uint32_t s) { (void)w; (void)s; return ENTITY_NULL; }
ComponentId World_RegisterComponent(World *w, const TypeInfo *t) { (void)w; (void)t; return COMPONENT_NONE; }
ComponentId World_FindComponent(const World *w, const char *n) { (void)w; (void)n; return COMPONENT_NONE; }
const TypeInfo *World_ComponentType(const World *w, ComponentId id) { (void)w; (void)id; return NULL; }
int      World_ComponentTypeCount(const World *w) { (void)w; return 0; }
void    *World_AddRaw(World *w, Entity e, ComponentId id) { (void)w; (void)e; (void)id; return NULL; }
void    *World_GetRaw(const World *w, Entity e, ComponentId id) { (void)w; (void)e; (void)id; return NULL; }
bool     World_Has(const World *w, Entity e, ComponentId id) { (void)w; (void)e; (void)id; return false; }
void     World_Remove(World *w, Entity e, ComponentId id) { (void)w; (void)e; (void)id; }
uint32_t World_ComponentCount(const World *w, ComponentId id) { (void)w; (void)id; return 0; }
int      World_EntityComponents(const World *w, Entity e, ComponentId *o, int m) { (void)w; (void)e; (void)o; (void)m; return 0; }
Query    World_Query(World *w, const ComponentId *ids, int n) { (void)ids; (void)n; Query q = { 0 }; q.world = w; q.pos = -1; return q; }
bool     Query_Next(Query *q) { (void)q; return false; }
void     World_QueryParallel(World *w, const ComponentId *ids, int n, QueryFn fn, void *u) { (void)w; (void)ids; (void)n; (void)fn; (void)u; }
void     World_QueueDestroy(World *w, Entity e) { (void)w; (void)e; }
void     World_Flush(World *w) { (void)w; }
