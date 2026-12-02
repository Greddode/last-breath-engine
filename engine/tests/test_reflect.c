#include "test.h"
#include "engine/reflect.h"
#include "engine/log.h"
#include "cJSON.h"
#include <stdlib.h>
#include <string.h>

// ---------- Test types ----------

typedef struct { float x; int32_t n; } Inner;
typedef struct { float x, y, z; } Vec3;
enum { MODE_IDLE, MODE_WALK, MODE_RUN };

typedef struct {
    bool          flag;
    int32_t       i;
    int32_t       ia[2];
    uint32_t      u;
    float         f;
    float         f3[3];          // FIELD_F32, count 3
    float         v2[2];
    Vec3          v3;
    Vec3          v3s[2];         // FIELD_VEC3, count 2
    float         v4[4];
    float         rot[4];
    unsigned char color[4];
    char          name[8];
    char          model[16];
    uint32_t      target;
    uint32_t      targets[3];     // FIELD_ENTITY, count 3
    int32_t       mode;
    Inner         inner;
    float         cache;          // TRANSIENT
} Thing;

static const FieldInfo inner_fields[] = {
    REFLECT_FIELD(Inner, x, FIELD_F32),
    REFLECT_FIELD(Inner, n, FIELD_I32, .min = 0, .max = 10),
};
static const Inner inner_defaults = { .x = 1.5f, .n = 4 };
static const TypeInfo InnerType = REFLECT_TYPE(Inner, inner_fields, &inner_defaults);

static const char *const mode_names[] = { "idle", "walk", "run" };

static const FieldInfo thing_fields[] = {
    REFLECT_FIELD(Thing, flag, FIELD_BOOL),
    REFLECT_FIELD(Thing, i, FIELD_I32),
    REFLECT_FIELD(Thing, ia, FIELD_I32),
    REFLECT_FIELD(Thing, u, FIELD_U32),
    REFLECT_FIELD(Thing, f, FIELD_F32, .min = 0, .max = 20, .tooltip = "m/s"),
    REFLECT_FIELD(Thing, f3, FIELD_F32),
    REFLECT_FIELD(Thing, v2, FIELD_VEC2),
    REFLECT_FIELD(Thing, v3, FIELD_VEC3),
    REFLECT_FIELD(Thing, v3s, FIELD_VEC3),
    REFLECT_FIELD(Thing, v4, FIELD_VEC4),
    REFLECT_FIELD(Thing, rot, FIELD_QUAT),
    REFLECT_FIELD(Thing, color, FIELD_COLOR),
    REFLECT_FIELD(Thing, name, FIELD_STRING),
    REFLECT_FIELD(Thing, model, FIELD_ASSET),
    REFLECT_FIELD(Thing, target, FIELD_ENTITY),
    REFLECT_FIELD(Thing, targets, FIELD_ENTITY),
    REFLECT_FIELD(Thing, mode, FIELD_ENUM, .enum_names = mode_names, .enum_count = 3),
    REFLECT_FIELD(Thing, inner, FIELD_STRUCT, .type = &InnerType),
    REFLECT_FIELD(Thing, cache, FIELD_F32, .flags = FIELD_TRANSIENT),
};
static const Thing thing_defaults = {
    .i = 7, .f = 5, .rot = { 0, 0, 0, 1 }, .color = { 255, 255, 255, 255 },
    .name = "thing", .mode = MODE_WALK, .inner = { 1.5f, 4 },
};
static const TypeInfo ThingType = REFLECT_TYPE(Thing, thing_fields, &thing_defaults);

// Every Log_Error, counted, so tests can check problems are reported
static int errors;
static void CountErrors(bool error, const char *text, void *user) {
    (void)text; (void)user;
    if (error) errors++;
}

// Field-by-field byte comparison (padding between fields is not compared)
static bool SameFields(const TypeInfo *t, const void *a, const void *b) {
    for (int i = 0; i < t->field_count; i++) {
        const FieldInfo *f = &t->fields[i];
        if (f->flags & FIELD_TRANSIENT) continue;
        if (memcmp((const char *)a + f->offset, (const char *)b + f->offset, f->size) != 0) {
            printf("    field %s differs\n", f->name);
            return false;
        }
    }
    return true;
}

static Thing Sample(void) {
    Thing t;
    Reflect_SetDefaults(&ThingType, &t);
    t.flag = true; t.i = -123456; t.ia[0] = 2147483647; t.ia[1] = -2147483647 - 1;
    t.u = 4294967295u; t.f = 0.1f; t.f3[0] = 1e-7f; t.f3[1] = -3.25f; t.f3[2] = 3.4e38f;
    t.v2[0] = 1; t.v2[1] = 2; t.v3 = (Vec3){ 3, 4, 5 };
    t.v3s[0] = (Vec3){ 6, 7, 8 }; t.v3s[1] = (Vec3){ 9, 10, 11.5f };
    t.v4[0] = 0.333333f; t.v4[3] = -1; t.rot[0] = 0.70710678f; t.rot[3] = 0.70710678f;
    t.color[0] = 1; t.color[1] = 2; t.color[2] = 3; t.color[3] = 0;
    strcpy(t.name, "hero");
    strcpy(t.model, "models/a.glb");
    t.target = 42; t.targets[0] = 1; t.targets[1] = 0; t.targets[2] = 99;
    t.mode = MODE_RUN; t.inner.x = -2.5f; t.inner.n = 9; t.cache = 77;
    return t;
}

static cJSON *Parse(const char *text) { return cJSON_Parse(text); }

// ---------- Tests ----------

TEST(field_macro) {
    const FieldInfo *f = Reflect_FindField(&ThingType, "f3");
    CHECK(f != NULL);
    CHECK_EQ_INT(f->offset, offsetof(Thing, f3));
    CHECK_EQ_INT(f->size, 12);
    CHECK_EQ_INT(f->count, 3);
    f = Reflect_FindField(&ThingType, "v3");
    CHECK_EQ_INT(f->count, 1);
    CHECK_EQ_INT(f->size, 12);
    f = Reflect_FindField(&ThingType, "v3s");
    CHECK_EQ_INT(f->count, 2);
    CHECK_EQ_INT(f->offset, offsetof(Thing, v3s));
    f = Reflect_FindField(&ThingType, "name");
    CHECK_EQ_INT(f->count, 1);
    CHECK_EQ_INT(f->size, 8);
    f = Reflect_FindField(&ThingType, "targets");
    CHECK_EQ_INT(f->count, 3);
    f = Reflect_FindField(&ThingType, "inner");
    CHECK_EQ_INT(f->count, 1);
    CHECK_EQ_INT(f->size, sizeof(Inner));
    CHECK(f->type == &InnerType);
    f = Reflect_FindField(&ThingType, "flag");
    CHECK_EQ_INT(f->count, 1);
    f = Reflect_FindField(&ThingType, "f");
    CHECK_NEAR(f->max, 20, 0);
    CHECK(strcmp(f->tooltip, "m/s") == 0);
    CHECK(Reflect_FindField(&ThingType, "cache")->flags & FIELD_TRANSIENT);
    CHECK(Reflect_FindField(&ThingType, "nope") == NULL);
    CHECK_EQ_INT(ThingType.size, sizeof(Thing));
    CHECK_EQ_INT(ThingType.align, _Alignof(Thing));
    CHECK_EQ_INT(ThingType.field_count, 19);
    CHECK(strcmp(ThingType.name, "Thing") == 0);
}

TEST(kind_names) {
    CHECK(strcmp(Reflect_KindName(FIELD_VEC3), "vec3") == 0);
    CHECK(strcmp(Reflect_KindName(FIELD_STRUCT), "struct") == 0);
    CHECK(strcmp(Reflect_KindName(FIELD_KIND_COUNT), "?") == 0);
    for (int k = 0; k < FIELD_KIND_COUNT; k++) CHECK(strcmp(Reflect_KindName((FieldKind)k), "?") != 0);
}

TEST(validate) {
    errors = 0;
    CHECK(Reflect_Validate(&InnerType));
    CHECK(Reflect_Validate(&ThingType));
    CHECK_EQ_INT(errors, 0);

    // One bad field at a time, in a copy of Thing's fields
    FieldInfo bad[19];
    TypeInfo t = ThingType;
    t.fields = bad;
    static const TypeInfo WrongSize = { .name = "Wrong", .size = 3 };
    for (int c = 0; c < 9; c++) {
        memcpy(bad, thing_fields, sizeof bad);
        switch (c) {
        case 0: bad[1].offset = sizeof(Thing) - 2; break;           // i runs off the end
        case 1: bad[7].size = 8; break;                             // VEC3 of 8 bytes
        case 2: bad[12].size = 0; bad[12].offset = 0; break;        // empty string
        case 3: bad[17].type = NULL; break;                         // struct with no type
        case 4: bad[17].type = &WrongSize; break;                   // struct of the wrong size
        case 5: bad[16].enum_names = NULL; break;                   // enum with no names
        case 6: bad[3].name = "i"; break;                           // two fields called i
        case 7: bad[5].count = 2; break;                            // count doesn't match size
        case 8: bad[0].kind = FIELD_KIND_COUNT; break;              // no such kind
        }
        errors = 0;
        CHECK(!Reflect_Validate(&t));
        CHECK(errors > 0);
    }

    // A struct that contains itself
    static FieldInfo loop_fields[1];
    static TypeInfo Loop = { .name = "Loop", .size = 4, .fields = loop_fields, .field_count = 1 };
    loop_fields[0] = (FieldInfo){ .name = "self", .kind = FIELD_STRUCT, .size = 4, .count = 1, .type = &Loop };
    CHECK(!Reflect_Validate(&Loop));
}

TEST(registry) {
    int before = Reflect_Count();
    CHECK(Reflect_Register(&InnerType));
    CHECK(Reflect_Register(&ThingType));
    CHECK_EQ_INT(Reflect_Count(), before + 2);
    CHECK(Reflect_Register(&ThingType));               // same pointer again
    TypeInfo copy = ThingType;
    CHECK(Reflect_Register(&copy));                    // same name and size
    CHECK_EQ_INT(Reflect_Count(), before + 2);
    CHECK(Reflect_Find("Thing") == &ThingType);
    CHECK(Reflect_Find("Inner") == &InnerType);
    CHECK(Reflect_Find("Nothing") == NULL);
    CHECK(Reflect_Find(NULL) == NULL);

    errors = 0;
    TypeInfo other = InnerType;
    other.name = "Thing";                              // a different type, a taken name
    CHECK(!Reflect_Register(&other));
    CHECK(errors > 0);
    CHECK(Reflect_Find("Thing") == &ThingType);

    bool seen = false;
    for (int i = 0; i < Reflect_Count(); i++) if (Reflect_At(i) == &ThingType) seen = true;
    CHECK(seen);
    CHECK(Reflect_At(-1) == NULL);
    CHECK(Reflect_At(Reflect_Count()) == NULL);

    // An invalid description is refused
    FieldInfo bad[1] = { REFLECT_FIELD(Inner, x, FIELD_VEC3) };
    TypeInfo broken = { .name = "Broken", .size = sizeof(Inner), .fields = bad, .field_count = 1 };
    CHECK(!Reflect_Register(&broken));
    CHECK(Reflect_Find("Broken") == NULL);
}

TEST(defaults) {
    Thing t;
    memset(&t, 0xAB, sizeof t);
    Reflect_SetDefaults(&ThingType, &t);
    CHECK_EQ_INT(t.i, 7);
    CHECK_NEAR(t.rot[3], 1, 0);
    CHECK(strcmp(t.name, "thing") == 0);
    CHECK_EQ_INT(t.inner.n, 4);
    TypeInfo nodef = InnerType;
    nodef.defaults = NULL;
    Inner in = { 3, 3 };
    Reflect_SetDefaults(&nodef, &in);
    CHECK_NEAR(in.x, 0, 0);
    CHECK_EQ_INT(in.n, 0);
}

static int map_calls;
static uint32_t ToScene(uint32_t id, void *user) { map_calls++; return id ? id + *(uint32_t *)user : 0; }
static uint32_t FromScene(uint32_t id, void *user) { map_calls++; return id ? id - *(uint32_t *)user : 0; }

TEST(round_trip) {
    Thing a = Sample();
    errors = 0;
    cJSON *j = Reflect_ToJSON(&ThingType, &a, NULL, NULL);
    CHECK(j != NULL);
    char *text = cJSON_Print(j);
    cJSON_Delete(j);
    cJSON *back = Parse(text);
    free(text);
    Thing b;
    Reflect_SetDefaults(&ThingType, &b);
    CHECK(Reflect_FromJSON(&ThingType, &b, back, NULL, NULL));
    cJSON_Delete(back);
    CHECK_EQ_INT(errors, 0);
    CHECK(SameFields(&ThingType, &a, &b));
    CHECK_NEAR(b.cache, 0, 0);                         // transient: not read back
    CHECK(b.flag);
    CHECK_EQ_INT(b.u, 4294967295u);
    CHECK_EQ_INT(b.ia[1], -2147483647 - 1);
    CHECK(strcmp(b.model, "models/a.glb") == 0);
}

TEST(json_shape) {
    Thing a = Sample();
    uint32_t offset = 1000;
    map_calls = 0;
    cJSON *j = Reflect_ToJSON(&ThingType, &a, ToScene, &offset);
    CHECK_EQ_INT(map_calls, 4);                        // target + 3 targets
    CHECK(cJSON_IsTrue(cJSON_GetObjectItem(j, "flag")));
    CHECK(cJSON_GetObjectItem(j, "cache") == NULL);    // transient: not written
    CHECK_EQ_INT(cJSON_GetObjectItem(j, "target")->valuedouble, 1042);
    cJSON *ts = cJSON_GetObjectItem(j, "targets");
    CHECK_EQ_INT(cJSON_GetArraySize(ts), 3);
    CHECK_EQ_INT(cJSON_GetArrayItem(ts, 1)->valuedouble, 0);
    CHECK_EQ_INT(cJSON_GetArrayItem(ts, 2)->valuedouble, 1099);
    CHECK(strcmp(cJSON_GetObjectItem(j, "mode")->valuestring, "run") == 0);
    CHECK(strcmp(cJSON_GetObjectItem(j, "name")->valuestring, "hero") == 0);
    cJSON *c = cJSON_GetObjectItem(j, "color");
    CHECK_EQ_INT(cJSON_GetArraySize(c), 4);
    CHECK_EQ_INT(cJSON_GetArrayItem(c, 2)->valuedouble, 3);
    cJSON *v3s = cJSON_GetObjectItem(j, "v3s");
    CHECK_EQ_INT(cJSON_GetArraySize(v3s), 2);
    CHECK(cJSON_IsArray(cJSON_GetArrayItem(v3s, 1)));
    CHECK_NEAR(cJSON_GetArrayItem(cJSON_GetArrayItem(v3s, 1), 2)->valuedouble, 11.5, 0);
    CHECK_EQ_INT(cJSON_GetArraySize(cJSON_GetObjectItem(j, "f3")), 3);
    CHECK(cJSON_IsNumber(cJSON_GetObjectItem(j, "f")));
    CHECK_EQ_INT(cJSON_GetArraySize(cJSON_GetObjectItem(j, "rot")), 4);
    cJSON *inner = cJSON_GetObjectItem(j, "inner");
    CHECK(cJSON_IsObject(inner));
    CHECK_EQ_INT(cJSON_GetObjectItem(inner, "n")->valuedouble, 9);

    // And back through the inverse map
    map_calls = 0;
    Thing b;
    Reflect_SetDefaults(&ThingType, &b);
    CHECK(Reflect_FromJSON(&ThingType, &b, j, FromScene, &offset));
    CHECK_EQ_INT(map_calls, 4);
    CHECK_EQ_INT(b.target, 42);
    CHECK_EQ_INT(b.targets[2], 99);
    CHECK(SameFields(&ThingType, &a, &b));
    cJSON_Delete(j);

    // A string array that fills its field with no terminator is written without overrun
    Thing full = a;
    memset(full.name, 'x', sizeof full.name);
    j = Reflect_ToJSON(&ThingType, &full, NULL, NULL);
    CHECK(strcmp(cJSON_GetObjectItem(j, "name")->valuestring, "xxxxxxxx") == 0);
    cJSON_Delete(j);
}

TEST(missing_extra_wrong) {
    Thing t;
    Reflect_SetDefaults(&ThingType, &t);
    errors = 0;
    cJSON *j = Parse("{ \"unknown\": 5, \"other\": { \"x\": 1 }, \"i\": 12, \"inner\": { \"n\": 2, \"zzz\": 1 } }");
    CHECK(Reflect_FromJSON(&ThingType, &t, j, NULL, NULL));
    cJSON_Delete(j);
    CHECK_EQ_INT(errors, 0);
    CHECK_EQ_INT(t.i, 12);
    CHECK_NEAR(t.f, 5, 0);                             // missing: kept
    CHECK(strcmp(t.name, "thing") == 0);
    CHECK_EQ_INT(t.inner.n, 2);
    CHECK_NEAR(t.inner.x, 1.5, 0);

    // Wrong kinds: skipped, logged, nothing changed
    Thing before = t;
    errors = 0;
    j = Parse("{ \"flag\": 1, \"i\": \"x\", \"ia\": 3, \"f\": [1], \"v3\": [1, 2], \"rot\": [1, 2, 3, \"w\"],"
              " \"color\": \"red\", \"name\": 5, \"target\": -1, \"mode\": \"fly\", \"inner\": 3,"
              " \"f3\": [1, \"b\", 3], \"u\": null, \"model\": [] }");
    CHECK(Reflect_FromJSON(&ThingType, &t, j, NULL, NULL));
    cJSON_Delete(j);
    CHECK_EQ_INT(errors, 14);                          // one per bad field (f3: its one bad element)
    CHECK_NEAR(t.f3[0], 1, 0);                         // array elements that were fine are read
    CHECK_NEAR(t.f3[2], 3, 0);
    t.f3[0] = before.f3[0]; t.f3[2] = before.f3[2];
    CHECK(SameFields(&ThingType, &before, &t));

    // Shorter / longer arrays
    j = Parse("{ \"targets\": [5], \"ia\": [1, 2, 3, 4] }");
    CHECK(Reflect_FromJSON(&ThingType, &t, j, NULL, NULL));
    cJSON_Delete(j);
    CHECK_EQ_INT(t.targets[0], 5);
    CHECK_EQ_INT(t.targets[1], 0);
    CHECK_EQ_INT(t.ia[0], 1);
    CHECK_EQ_INT(t.ia[1], 2);
    CHECK_EQ_INT(t.mode, MODE_WALK);

    // Not an object
    j = Parse("[1, 2]");
    CHECK(!Reflect_FromJSON(&ThingType, &t, j, NULL, NULL));
    cJSON_Delete(j);
    CHECK(!Reflect_FromJSON(&ThingType, &t, NULL, NULL, NULL));
}

TEST(numbers) {
    Thing t;
    Reflect_SetDefaults(&ThingType, &t);
    errors = 0;
    cJSON *j = Parse("{ \"i\": 1e12, \"ia\": [-1e12, 3.9], \"u\": -5, \"color\": [300, -2, 127.6, 0],"
                     " \"mode\": 2 }");
    CHECK(Reflect_FromJSON(&ThingType, &t, j, NULL, NULL));
    cJSON_Delete(j);
    CHECK_EQ_INT(t.i, 2147483647);
    CHECK_EQ_INT(t.ia[0], -2147483647 - 1);
    CHECK_EQ_INT(t.ia[1], 3);
    CHECK_EQ_INT(t.u, 0);
    CHECK_EQ_INT(t.color[0], 255);
    CHECK_EQ_INT(t.color[1], 0);
    CHECK_EQ_INT(t.color[2], 128);
    CHECK_EQ_INT(t.mode, MODE_RUN);
    CHECK_EQ_INT(errors, 3);                           // the three clamped integers

    // Non-finite and out-of-range numbers are refused
    Thing before = t;
    errors = 0;
    j = Parse("{ \"f\": 1e999, \"v2\": [1, -1e999], \"i\": -1e999, \"mode\": 3, \"target\": 1.5,"
              " \"inner\": { \"x\": 1e300 } }");
    CHECK(Reflect_FromJSON(&ThingType, &t, j, NULL, NULL));
    cJSON_Delete(j);
    CHECK_EQ_INT(errors, 6);
    CHECK(SameFields(&ThingType, &before, &t));

    // NaN is saved as 0 rather than as null
    t.f = NAN;
    j = Reflect_ToJSON(&ThingType, &t, NULL, NULL);
    CHECK(cJSON_IsNumber(cJSON_GetObjectItem(j, "f")));
    cJSON_Delete(j);
}

TEST(long_strings) {
    Thing t;
    Reflect_SetDefaults(&ThingType, &t);
    memset(t.name, 'q', sizeof t.name);
    errors = 0;
    cJSON *j = Parse("{ \"name\": \"abcdefghijklmnop\", \"model\": \"\" }");
    CHECK(Reflect_FromJSON(&ThingType, &t, j, NULL, NULL));
    cJSON_Delete(j);
    CHECK(strcmp(t.name, "abcdefg") == 0);
    CHECK_EQ_INT(t.name[7], 0);
    CHECK_EQ_INT(t.model[0], 0);
    CHECK_EQ_INT(errors, 1);

    // Exactly fits: 7 characters and the terminator
    j = Parse("{ \"name\": \"1234567\" }");
    Reflect_FromJSON(&ThingType, &t, j, NULL, NULL);
    cJSON_Delete(j);
    CHECK(strcmp(t.name, "1234567") == 0);

    // A cut inside a UTF-8 character drops the whole character ("abcde" + two-byte e-acute)
    j = Parse("{ \"name\": \"abcde\\u00e9z\" }");
    Reflect_FromJSON(&ThingType, &t, j, NULL, NULL);
    cJSON_Delete(j);
    CHECK(strcmp(t.name, "abcde\xc3\xa9") == 0);
    j = Parse("{ \"name\": \"abcdef\\u00e9\" }");
    Reflect_FromJSON(&ThingType, &t, j, NULL, NULL);
    cJSON_Delete(j);
    CHECK(strcmp(t.name, "abcdef") == 0);
    for (int i = 6; i < 8; i++) CHECK_EQ_INT(t.name[i], 0);
}

int main(void) {
    Log_SetHook(CountErrors, NULL);
    RUN(field_macro);
    RUN(kind_names);
    RUN(validate);
    RUN(registry);
    RUN(defaults);
    RUN(round_trip);
    RUN(json_shape);
    RUN(missing_extra_wrong);
    RUN(numbers);
    RUN(long_strings);
    return TEST_RESULT();
}
