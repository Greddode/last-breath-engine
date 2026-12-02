#include "test.h"
#include "engine/scene.h"
#include "cJSON.h"
#include <raymath.h>
#include <string.h>

static int child_count(const World *w, Entity e) {
    int n = 0;
    for (Entity c = e ? Scene_FirstChild(w, e) : Scene_FirstRoot(w); c; c = Scene_NextSibling(w, c)) n++;
    return n;
}

TEST(tree_building) {
    World *w = World_Create();
    Entity a = Scene_Create(w, "A", ENTITY_NULL);
    Entity b = Scene_Create(w, "B", ENTITY_NULL);
    Entity c = Scene_Create(w, "C", a);
    Entity d = Scene_Create(w, "D", a);
    CHECK(Scene_FirstRoot(w) == a);
    CHECK(Scene_NextSibling(w, a) == b);
    CHECK_EQ_INT(child_count(w, ENTITY_NULL), 2);
    CHECK_EQ_INT(child_count(w, a), 2);
    CHECK(Scene_FirstChild(w, a) == c && Scene_NextSibling(w, c) == d);
    CHECK(Scene_Parent(w, d) == a);
    CHECK(strcmp(Scene_Name(w, d), "D") == 0);
    Scene_SetName(w, d, "Door");
    CHECK(strcmp(Scene_Name(w, d), "Door") == 0);

    CHECK(Scene_SetParent(w, d, a, c, false));                 // reorder: D before C
    CHECK(Scene_FirstChild(w, a) == d && Scene_NextSibling(w, d) == c);
    CHECK(!Scene_SetParent(w, a, c, ENTITY_NULL, false));      // no cycles
    CHECK(Scene_SetParent(w, c, b, ENTITY_NULL, false));
    CHECK(Scene_IsAncestor(w, b, c) && !Scene_IsAncestor(w, a, c));
    CHECK(Scene_SetParent(w, b, ENTITY_NULL, a, false));       // B becomes the first root
    CHECK(Scene_FirstRoot(w) == b);

    Scene_DestroyTree(w, b);
    CHECK(!World_IsAlive(w, b) && !World_IsAlive(w, c));
    CHECK(Scene_FirstRoot(w) == a);
    CHECK_EQ_INT(World_EntityCount(w), 2);
    World_Destroy(w);
}

TEST(transforms) {
    World *w = World_Create();
    SceneIds ids = Scene_Register(w);
    Entity p = Scene_Create(w, "Parent", ENTITY_NULL);
    Entity c = Scene_Create(w, "Child", p);
    CTransform *pt = World_GetRaw(w, p, ids.transform);
    CHECK_NEAR(pt->scale.x, 1, 0);                             // defaults
    CHECK_NEAR(pt->rotation.w, 1, 0);
    pt->position = (Vector3){ 10, 0, 0 };
    pt->rotation = QuaternionFromAxisAngle((Vector3){ 0, 1, 0 }, PI / 2);
    pt->scale = (Vector3){ 2, 2, 2 };
    ((CTransform *)World_GetRaw(w, c, ids.transform))->position = (Vector3){ 1, 0, 0 };

    Vector3 wp = Scene_WorldPosition(w, c);                    // +x turned 90° about y = -z, scaled 2
    CHECK_NEAR(wp.x, 10, 1e-4); CHECK_NEAR(wp.y, 0, 1e-4); CHECK_NEAR(wp.z, -2, 1e-4);
    Scene_UpdateTransforms(w);
    Matrix m = ((CWorldTransform *)World_GetRaw(w, c, ids.world_transform))->matrix;
    CHECK_NEAR(m.m12, 10, 1e-4); CHECK_NEAR(m.m14, -2, 1e-4);

    // keep_world: moving the child to the root leaves it where it was
    CHECK(Scene_SetParent(w, c, ENTITY_NULL, ENTITY_NULL, true));
    wp = Scene_WorldPosition(w, c);
    CHECK_NEAR(wp.x, 10, 1e-3); CHECK_NEAR(wp.z, -2, 1e-3);
    CTransform *ct = World_GetRaw(w, c, ids.transform);
    CHECK_NEAR(ct->scale.x, 2, 1e-3);

    Scene_SetWorldPosition(w, c, (Vector3){ 1, 2, 3 });
    wp = Scene_WorldPosition(w, c);
    CHECK_NEAR(wp.y, 2, 1e-4);
    World_Destroy(w);
}

typedef struct { Entity target; int value; } Link;
static const FieldInfo link_fields[] = {
    REFLECT_FIELD(Link, target, FIELD_ENTITY),
    REFLECT_FIELD(Link, value, FIELD_I32),
};
static const TypeInfo LinkType = REFLECT_TYPE(Link, link_fields, NULL);

TEST(json_round_trip) {
    World *w = World_Create();
    SceneIds ids = Scene_Register(w);
    ComponentId LINK = World_RegisterComponent(w, &LinkType);
    Entity a = Scene_Create(w, "A", ENTITY_NULL);
    Entity b = Scene_Create(w, "B", a);
    Scene_Create(w, "C", a);
    ((CTransform *)World_GetRaw(w, b, ids.transform))->position = (Vector3){ 1, 2, 3 };
    Link *l = World_Add(w, b, Link, LINK);
    l->target = a; l->value = 7;
    CModel *mdl = World_Add(w, a, CModel, ids.model);
    strcpy(mdl->path, "assets/tree.glb");

    cJSON *json = Scene_ToJSON(w, NULL, 0);
    CHECK(json != NULL);
    World *v = World_Create();
    Scene_Create(v, "Already here", ENTITY_NULL);
    Entity roots[4];
    CHECK_EQ_INT(Scene_FromJSON(v, json, ENTITY_NULL, roots, 4), 1);
    cJSON_Delete(json);

    Entity a2 = roots[0];
    CHECK(strcmp(Scene_Name(v, a2), "A") == 0);
    CHECK_EQ_INT(child_count(v, a2), 2);
    CHECK_EQ_INT(child_count(v, ENTITY_NULL), 2);              // next to what was there
    Entity b2 = Scene_FirstChild(v, a2);
    CHECK(strcmp(Scene_Name(v, b2), "B") == 0);
    CHECK(strcmp(Scene_Name(v, Scene_NextSibling(v, b2)), "C") == 0);
    Vector3 p = Scene_WorldPosition(v, b2);
    CHECK_NEAR(p.z, 3, 1e-5);
    ComponentId link2 = World_FindComponent(v, "Link");        // found through the registry
    CHECK(link2 != COMPONENT_NONE);
    Link *l2 = World_GetRaw(v, b2, link2);
    CHECK(l2 && l2->target == a2 && l2->value == 7);           // reference remapped
    CModel *m2 = World_GetRaw(v, a2, World_FindComponent(v, "Model"));
    CHECK(m2 && strcmp(m2->path, "assets/tree.glb") == 0);
    World_Destroy(v);
    World_Destroy(w);
}

int main(void) {
    RUN(tree_building);
    RUN(transforms);
    RUN(json_round_trip);
    return TEST_RESULT();
}
