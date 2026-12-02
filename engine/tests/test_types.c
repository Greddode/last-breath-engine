#include "test.h"
#include "engine/ecs.h"
#include "engine/game_api.h"
#include <stdlib.h>
#include <string.h>

// Component types that come from code which can be unloaded (a game library the editor
// rebuilds): owned copies, and data carried over when a struct changes.

typedef struct { int hp; float armor; } HealthV1;
typedef struct { float armor; int hp; int max_hp; } HealthV2;   // reordered, one field more

static const HealthV2 v2_defaults = { 0, 0, 100 };

// Builds a description in heap memory (as if it lived in a library), so it can be freed
static TypeInfo *heap_type(int version) {
    FieldInfo *f = calloc(3, sizeof *f);
    TypeInfo *t = calloc(1, sizeof *t);
    char *name = malloc(8), *n_hp = malloc(4), *n_armor = malloc(8), *n_max = malloc(8);
    strcpy(name, "Health"); strcpy(n_hp, "hp"); strcpy(n_armor, "armor"); strcpy(n_max, "max_hp");
    if (version == 1) {
        f[0] = (FieldInfo){ .name = n_hp, .kind = FIELD_I32, .offset = offsetof(HealthV1, hp), .size = 4, .count = 1 };
        f[1] = (FieldInfo){ .name = n_armor, .kind = FIELD_F32, .offset = offsetof(HealthV1, armor), .size = 4, .count = 1 };
        *t = (TypeInfo){ .name = name, .size = sizeof(HealthV1), .align = _Alignof(HealthV1), .fields = f, .field_count = 2 };
        free(n_max);
    } else {
        f[0] = (FieldInfo){ .name = n_armor, .kind = FIELD_F32, .offset = offsetof(HealthV2, armor), .size = 4, .count = 1 };
        f[1] = (FieldInfo){ .name = n_hp, .kind = FIELD_I32, .offset = offsetof(HealthV2, hp), .size = 4, .count = 1 };
        f[2] = (FieldInfo){ .name = n_max, .kind = FIELD_I32, .offset = offsetof(HealthV2, max_hp), .size = 4, .count = 1 };
        *t = (TypeInfo){ .name = name, .size = sizeof(HealthV2), .align = _Alignof(HealthV2), .fields = f, .field_count = 3, .defaults = &v2_defaults };
    }
    return t;
}

static void free_heap_type(TypeInfo *t) {
    for (int i = 0; i < t->field_count; i++) free((char *)t->fields[i].name);
    free((FieldInfo *)t->fields);
    free((char *)t->name);
    free(t);
}

TEST(own_survives_unload) {
    TypeInfo *v1 = heap_type(1);
    const TypeInfo *owned = Reflect_Own(v1);
    CHECK(owned && owned != v1);
    CHECK(Reflect_SameLayout(owned, v1));
    CHECK(Reflect_Own(v1) == owned);                       // same description: same copy
    free_heap_type(v1);                                    // the "library" is gone
    CHECK(Reflect_Find("Health") == owned);
    CHECK(strcmp(owned->fields[1].name, "armor") == 0);
}

TEST(retype_carries_data) {
    World *w = World_Create();
    ComponentId id = World_RegisterComponent(w, Reflect_Find("Health"));
    Entity e[3];
    for (int i = 0; i < 3; i++) {
        e[i] = World_CreateEntity(w);
        HealthV1 *h = World_AddRaw(w, e[i], id);
        h->hp = 10 * (i + 1); h->armor = 0.5f * (float)i;
    }
    World *before = World_Clone(w);                         // an undo copy made before the rebuild

    TypeInfo *v2 = heap_type(2);
    const TypeInfo *owned2 = Reflect_Own(v2);
    free_heap_type(v2);
    CHECK(owned2 && Reflect_Find("Health") == owned2);
    CHECK(!Reflect_SameLayout(owned2, World_ComponentType(w, id)));
    World_UpdateTypes(w);
    CHECK(World_ComponentType(w, id) == owned2);
    for (int i = 0; i < 3; i++) {
        HealthV2 *h = World_GetRaw(w, e[i], id);
        CHECK(h != NULL);
        CHECK_EQ_INT(h->hp, 10 * (i + 1));
        CHECK_NEAR(h->armor, 0.5 * i, 1e-6);
        CHECK_EQ_INT(h->max_hp, 100);                      // new field: from the defaults
    }
    Entity f = World_CreateEntity(w);
    HealthV2 *nh = World_AddRaw(w, f, id);
    CHECK_EQ_INT(nh->max_hp, 100);

    World_UpdateTypes(before);                              // the old copy catches up too
    CHECK_EQ_INT(((HealthV2 *)World_GetRaw(before, e[2], id))->hp, 30);
    World_Destroy(before);
    World_Destroy(w);
}

static const FieldInfo tag_fields[] = { { .name = "on", .kind = FIELD_BOOL, .offset = 0, .size = 1, .count = 1 } };
static const TypeInfo TagType = { .name = "GameTag", .size = 1, .align = 1, .fields = tag_fields, .field_count = 1 };
static const TypeInfo *const types[] = { &TagType, NULL };

TEST(game_apply_types) {
    GameAPI api = { .api_version = GAME_API_VERSION, .name = "test", .types = types };
    Game_ApplyTypes(&api, NULL);                            // owned only (before a scene loads)
    CHECK(Reflect_Find("GameTag") && Reflect_Find("GameTag") != &TagType);
    World *w = World_Create();
    Game_ApplyTypes(&api, w);
    ComponentId id = World_FindComponent(w, "GameTag");
    CHECK(id != COMPONENT_NONE);
    CHECK(World_ComponentType(w, id) == Reflect_Find("GameTag"));
    Game_ApplyTypes(&api, w);                               // again: nothing changes
    CHECK_EQ_INT(World_ComponentTypeCount(w), 1);
    World_Destroy(w);
}

int main(void) {
    RUN(own_survives_unload);
    RUN(retype_carries_data);
    RUN(game_apply_types);
    return TEST_RESULT();
}
