#ifndef ENGINE_REFLECT_H
#define ENGINE_REFLECT_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Reflection: a description of a C struct's fields that the engine can read at run time.
//
// The editor's inspector draws a component from it, scenes are saved and loaded with it,
// and the Lua bindings will be generated from it. A type is described once, next to its
// definition:
//
//     typedef struct { float speed; int lives; char title[32]; } Hero;
//
//     static const FieldInfo hero_fields[] = {
//         REFLECT_FIELD(Hero, speed, FIELD_F32, .min = 0, .max = 20, .tooltip = "m/s"),
//         REFLECT_FIELD(Hero, lives, FIELD_I32),
//         REFLECT_FIELD(Hero, title, FIELD_STRING),
//     };
//     static const Hero hero_defaults = { .speed = 5, .lives = 3 };
//     const TypeInfo HeroType = REFLECT_TYPE(Hero, hero_fields, &hero_defaults);
//
// Reflected types are plain data: they are copied with memcpy and must not own heap
// memory. Text is a fixed char array (FIELD_STRING). Field and type names are the names
// written in files, so renaming one breaks old files.

typedef enum {
    FIELD_BOOL,       // bool
    FIELD_I32,        // int32_t / int
    FIELD_U32,        // uint32_t
    FIELD_F32,        // float
    FIELD_VEC2,       // 2 floats (raylib Vector2 or float[2])
    FIELD_VEC3,       // 3 floats
    FIELD_VEC4,       // 4 floats
    FIELD_QUAT,       // 4 floats, x y z w (a rotation; the inspector shows angles)
    FIELD_COLOR,      // 4 bytes r g b a
    FIELD_STRING,     // char array, zero-terminated; its size is the field's size
    FIELD_ASSET,      // like STRING, a path to a file in the project
    FIELD_ENTITY,     // uint32_t Entity (see ecs.h); remapped when scenes load
    FIELD_ENUM,       // int32_t with names (enum_names / enum_count)
    FIELD_STRUCT,     // a nested reflected struct (type)
    FIELD_KIND_COUNT
} FieldKind;

enum {
    FIELD_HIDDEN    = 1 << 0,   // not shown in the inspector
    FIELD_READONLY  = 1 << 1,   // shown, not editable
    FIELD_TRANSIENT = 1 << 2,   // not saved (worked out at run time)
    FIELD_ANGLE     = 1 << 3,   // radians, shown in degrees
};

struct TypeInfo;

typedef struct FieldInfo {
    const char *name;
    FieldKind   kind;
    uint32_t    offset;          // bytes from the start of the struct
    uint32_t    size;            // bytes of the whole field (all elements of an array)
    uint32_t    count;           // array elements (1 = not an array; STRING counts as 1)
    uint32_t    flags;
    float       min, max, step;  // inspector limits; min == max means no limit
    const char *tooltip;
    const struct TypeInfo *type;               // FIELD_STRUCT
    const char *const     *enum_names;         // FIELD_ENUM: value i is called enum_names[i]
    int                    enum_count;
} FieldInfo;

typedef struct TypeInfo {
    const char      *name;
    uint32_t         size, align;
    const FieldInfo *fields;
    int              field_count;
    const void      *defaults;   // a value new objects start as (NULL = all zero)
} TypeInfo;

// Field description. The array count is worked out from the field's size (1 for STRING,
// ASSET and STRUCT); add designated initialisers for the rest (.min, .flags, .type ...).
// A FIELD_STRUCT array is not supported: wrap it in a struct, or use separate fields.
#define REFLECT_FIELD(T, f, kind_, ...)                                            \
    { .name = #f, .kind = (kind_), .offset = (uint32_t)offsetof(T, f),             \
      .size = (uint32_t)sizeof(((T *)0)->f),                                       \
      .count = REFLECT_COUNT_OF((kind_), (uint32_t)sizeof(((T *)0)->f)), __VA_ARGS__ }

// Bytes of one element of a kind (0 for STRING/ASSET/STRUCT), and elements in a field: a
// constant expression, so descriptions can be static data.
#define REFLECT_KIND_SIZE(k)                                                       \
    ((k) == FIELD_BOOL ? (uint32_t)sizeof(bool) : (k) == FIELD_COLOR ? 4u :        \
     (k) == FIELD_VEC2 ? 8u : (k) == FIELD_VEC3 ? 12u :                            \
     ((k) == FIELD_VEC4 || (k) == FIELD_QUAT) ? 16u :                              \
     ((k) == FIELD_STRING || (k) == FIELD_ASSET || (k) == FIELD_STRUCT) ? 0u : 4u)
#define REFLECT_COUNT_OF(k, size)                                                  \
    (REFLECT_KIND_SIZE(k) == 0u ? 1u : (uint32_t)(size) / REFLECT_KIND_SIZE(k))

#define REFLECT_TYPE(T, fields_, defaults_)                                        \
    { .name = #T, .size = (uint32_t)sizeof(T), .align = (uint32_t)_Alignof(T),     \
      .fields = (fields_), .field_count = (int)(sizeof(fields_) / sizeof((fields_)[0])), \
      .defaults = (defaults_) }

const char *Reflect_KindName(FieldKind kind);

// ---------- Registry ----------

bool             Reflect_Register(const TypeInfo *t);     // false if the name is taken by another
const TypeInfo  *Reflect_Find(const char *name);
// For types described in code that may be unloaded (a game library the editor reloads):
// registers an engine-owned deep copy of t and returns it. Called again with the same
// description it returns the same copy; with a changed one, a new copy that replaces the
// old under that name (Reflect_Find returns the newest; old copies stay valid).
const TypeInfo  *Reflect_Own(const TypeInfo *t);
// Same name, size and fields (names, kinds, offsets, sizes): data can be kept as it is.
bool             Reflect_SameLayout(const TypeInfo *a, const TypeInfo *b);
int              Reflect_Count(void);
const TypeInfo  *Reflect_At(int i);
const FieldInfo *Reflect_FindField(const TypeInfo *t, const char *name);
// Checks a description: offsets inside the struct, sizes match kinds, names unique.
// Logs each problem; true if none.
bool             Reflect_Validate(const TypeInfo *t);

static inline void *Reflect_FieldPtr(void *obj, const FieldInfo *f) { return (char *)obj + f->offset; }
void Reflect_SetDefaults(const TypeInfo *t, void *obj);   // the type's defaults, or zero

// ---------- JSON ----------
// Written as an object of field name -> value: numbers, true/false, strings, arrays of
// numbers for vectors and colours, a name string for enums, a nested object for structs,
// an array of those for array fields. TRANSIENT fields are skipped.

struct cJSON;

// Entity fields pass through these on the way out and in (scene ids <-> live entities).
// NULL = written and read as they are.
typedef uint32_t (*ReflectEntityMap)(uint32_t id, void *user);

struct cJSON *Reflect_ToJSON(const TypeInfo *t, const void *obj, ReflectEntityMap map, void *user);
// Reads what it finds into obj: unknown names are ignored, missing ones keep their value,
// a value of the wrong kind is skipped with a log line. False if json is not an object.
bool          Reflect_FromJSON(const TypeInfo *t, void *obj, const struct cJSON *json,
                               ReflectEntityMap map, void *user);

#endif
