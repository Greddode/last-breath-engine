#include "test.h"
#include "engine/ecs.h"
#include "engine/jobs.h"
#include <stdlib.h>
#include <string.h>

typedef struct { float x, y, z; } Pos;
typedef struct { float x, y, z; } Vel;
typedef struct { int hp; float scale; } Stats;
typedef struct { char unused; } Tag;

static const FieldInfo pos_fields[] = { REFLECT_FIELD(Pos, x, FIELD_F32), REFLECT_FIELD(Pos, y, FIELD_F32), REFLECT_FIELD(Pos, z, FIELD_F32) };
static const FieldInfo vel_fields[] = { REFLECT_FIELD(Vel, x, FIELD_F32), REFLECT_FIELD(Vel, y, FIELD_F32), REFLECT_FIELD(Vel, z, FIELD_F32) };
static const FieldInfo stats_fields[] = { REFLECT_FIELD(Stats, hp, FIELD_I32), REFLECT_FIELD(Stats, scale, FIELD_F32) };
static const FieldInfo tag_fields[] = { REFLECT_FIELD(Tag, unused, FIELD_BOOL, .flags = FIELD_HIDDEN) };
static const Stats stats_defaults = { .hp = 100, .scale = 1.0f };
static const TypeInfo PosType = REFLECT_TYPE(Pos, pos_fields, NULL);
static const TypeInfo VelType = REFLECT_TYPE(Vel, vel_fields, NULL);
static const TypeInfo StatsType = REFLECT_TYPE(Stats, stats_fields, &stats_defaults);
static const TypeInfo TagType = REFLECT_TYPE(Tag, tag_fields, NULL);

static World *w;
static ComponentId POS, VEL, STATS, TAG;

static void fresh(void) {
    if (w) World_Destroy(w);
    w = World_Create();
    POS = World_RegisterComponent(w, &PosType);
    VEL = World_RegisterComponent(w, &VelType);
    STATS = World_RegisterComponent(w, &StatsType);
    TAG = World_RegisterComponent(w, &TagType);
}

TEST(registration) {
    fresh();
    CHECK(POS != COMPONENT_NONE && VEL != POS && STATS != VEL);
    CHECK_EQ_INT(World_RegisterComponent(w, &PosType), POS);        // again: same id
    CHECK_EQ_INT(World_FindComponent(w, "Stats"), STATS);
    CHECK_EQ_INT(World_FindComponent(w, "Nope"), COMPONENT_NONE);
    CHECK(World_ComponentType(w, VEL) == &VelType);
    CHECK_EQ_INT(World_ComponentTypeCount(w), 4);
}

TEST(entities_and_generations) {
    fresh();
    Entity a = World_CreateEntity(w), b = World_CreateEntity(w);
    CHECK(a != ENTITY_NULL && b != ENTITY_NULL && a != b);
    CHECK(World_IsAlive(w, a));
    CHECK(!World_IsAlive(w, ENTITY_NULL));
    CHECK_EQ_INT(World_EntityCount(w), 2);
    World_Add(w, a, Pos, POS)->x = 5;
    World_DestroyEntity(w, a);
    CHECK(!World_IsAlive(w, a));
    CHECK(World_GetRaw(w, a, POS) == NULL);
    Entity c = World_CreateEntity(w);                     // reuses a's slot, new generation
    CHECK_EQ_INT(Entity_Index(c), Entity_Index(a));
    CHECK(c != a);
    CHECK(!World_IsAlive(w, a));
    CHECK(World_GetRaw(w, c, POS) == NULL);                // a's old component is gone
    CHECK(!World_Has(w, a, POS));
    World_Add(w, c, Pos, POS);
    CHECK(World_GetRaw(w, a, POS) == NULL);                // the stale handle reaches nothing
    CHECK_EQ_INT(World_EntityCount(w), 2);
}

TEST(add_get_remove_defaults) {
    fresh();
    Entity e = World_CreateEntity(w);
    Stats *s = World_Add(w, e, Stats, STATS);
    CHECK(s != NULL);
    CHECK_EQ_INT(s->hp, 100);                              // started from the type's defaults
    CHECK_NEAR(s->scale, 1.0, 0);
    s->hp = 7;
    CHECK(World_Add(w, e, Stats, STATS) == s);             // adding again returns the same one
    CHECK_EQ_INT(World_Get(w, e, Stats, STATS)->hp, 7);
    CHECK(World_Has(w, e, STATS) && !World_Has(w, e, POS));
    ComponentId ids[8];
    World_Add(w, e, Pos, POS);
    CHECK_EQ_INT(World_EntityComponents(w, e, ids, 8), 2);
    World_Remove(w, e, STATS);
    CHECK(!World_Has(w, e, STATS));
    CHECK_EQ_INT(World_ComponentCount(w, STATS), 0);
    CHECK(World_AddRaw(w, ENTITY_NULL, POS) == NULL);
}

TEST(packed_after_removals) {
    fresh();
    Entity e[100];
    for (int i = 0; i < 100; i++) { e[i] = World_CreateEntity(w); World_Add(w, e[i], Pos, POS)->x = (float)i; }
    for (int i = 0; i < 100; i += 2) World_Remove(w, e[i], POS);
    CHECK_EQ_INT(World_ComponentCount(w, POS), 50);
    for (int i = 1; i < 100; i += 2) CHECK_NEAR(World_Get(w, e[i], Pos, POS)->x, i, 0);
}

TEST(queries) {
    fresh();
    for (int i = 0; i < 1000; i++) {
        Entity e = World_CreateEntity(w);
        World_Add(w, e, Pos, POS)->x = (float)i;
        if (i % 2 == 0) World_Add(w, e, Vel, VEL)->x = 1;
        if (i % 3 == 0) World_Add(w, e, Stats, STATS);
    }
    ComponentId pv[] = { POS, VEL }, pvs[] = { POS, VEL, STATS }, one[] = { STATS };
    int n = 0;
    for (Query q = World_Query(w, pv, 2); Query_Next(&q);) {
        Pos *p = q.data[0]; Vel *v = q.data[1];
        p->x += v->x;
        n++;
    }
    CHECK_EQ_INT(n, 500);
    n = 0;
    for (Query q = World_Query(w, pvs, 3); Query_Next(&q);) n++;
    CHECK_EQ_INT(n, 167);                                   // multiples of 6 below 1000
    n = 0;
    for (Query q = World_Query(w, one, 1); Query_Next(&q);) n++;
    CHECK_EQ_INT(n, 334);
    ComponentId bad[] = { POS, (ComponentId)900 };
    Query q = World_Query(w, bad, 2);
    CHECK(!Query_Next(&q));
}

TEST(removal_while_iterating) {
    fresh();
    for (int i = 0; i < 300; i++) { Entity e = World_CreateEntity(w); World_Add(w, e, Pos, POS)->x = (float)i; World_Add(w, e, Vel, VEL); }
    ComponentId pv[] = { POS, VEL };
    int seen = 0;
    for (Query q = World_Query(w, pv, 2); Query_Next(&q);) {
        seen++;
        if ((int)((Pos *)q.data[0])->x % 3 == 0) World_DestroyEntity(w, q.entity);   // the current one
    }
    CHECK_EQ_INT(seen, 300);
    CHECK_EQ_INT(World_EntityCount(w), 200);
    CHECK_EQ_INT(World_ComponentCount(w, POS), 200);
}

TEST(queue_destroy_and_flush) {
    fresh();
    Entity a = World_CreateEntity(w), b = World_CreateEntity(w);
    World_QueueDestroy(w, a);
    World_QueueDestroy(w, a);                                // twice is harmless
    CHECK(World_IsAlive(w, a));
    World_Flush(w);
    CHECK(!World_IsAlive(w, a) && World_IsAlive(w, b));
}

TEST(clone_and_clear) {
    fresh();
    Entity e = World_CreateEntity(w);
    World_Add(w, e, Stats, STATS)->hp = 42;
    World *c = World_Clone(w);
    CHECK(c != NULL);
    CHECK(World_IsAlive(c, e));
    CHECK_EQ_INT(World_Get(c, e, Stats, STATS)->hp, 42);
    World_Get(c, e, Stats, STATS)->hp = 1;                   // the clone is separate
    CHECK_EQ_INT(World_Get(w, e, Stats, STATS)->hp, 42);
    Entity f = World_CreateEntity(c);
    CHECK(World_IsAlive(c, f) && !World_IsAlive(w, f));
    World_Destroy(c);

    World_Clear(w);
    CHECK_EQ_INT(World_EntityCount(w), 0);
    CHECK(!World_IsAlive(w, e));
    CHECK_EQ_INT(World_ComponentTypeCount(w), 4);
    Entity g = World_CreateEntity(w);
    CHECK(g != e);                                           // old handles stay dead
    CHECK(World_Get(w, g, Stats, STATS) == NULL);
}

TEST(slots_listing) {
    fresh();
    Entity e[10];
    for (int i = 0; i < 10; i++) e[i] = World_CreateEntity(w);
    World_DestroyEntity(w, e[3]);
    int live = 0;
    for (uint32_t s = 0; s < World_SlotCount(w); s++) if (World_EntityInSlot(w, s)) live++;
    CHECK_EQ_INT(live, 9);
}

static void move_one(Entity e, void **data, void *user, int thread) {
    (void)e; (void)user; (void)thread;
    Pos *p = data[0]; const Vel *v = data[1];
    p->x += v->x;
}

TEST(parallel_query) {
    fresh();
    const int N = 200000;
    for (int i = 0; i < N; i++) {
        Entity e = World_CreateEntity(w);
        World_Add(w, e, Pos, POS);
        World_Add(w, e, Vel, VEL)->x = 2;
    }
    ComponentId pv[] = { POS, VEL };
    World_QueryParallel(w, pv, 2, move_one, NULL);
    double sum = 0;
    for (Query q = World_Query(w, pv, 2); Query_Next(&q);) sum += ((Pos *)q.data[0])->x;
    CHECK_NEAR(sum, 2.0 * N, 0.5);
}

TEST(many_entities) {
    fresh();
    const int N = 1000000;
    for (int i = 0; i < N; i++) { Entity e = World_CreateEntity(w); if (i % 7 == 0) World_Add(w, e, Tag, TAG); }
    CHECK_EQ_INT(World_EntityCount(w), N);
    CHECK_EQ_INT(World_ComponentCount(w, TAG), (N + 6) / 7);
}

int main(void) {
    RUN(registration);
    RUN(entities_and_generations);
    RUN(add_get_remove_defaults);
    RUN(packed_after_removals);
    RUN(queries);
    RUN(removal_while_iterating);
    RUN(queue_destroy_and_flush);
    RUN(clone_and_clear);
    RUN(slots_listing);
    RUN(parallel_query);
    Jobs_Init(0);
    RUN(parallel_query);                                     // again, on every core
    Jobs_Shutdown();
    RUN(many_entities);
    World_Destroy(w);
    return TEST_RESULT();
}
