#include "engine/reflect.h"
#include "engine/log.h"
#include "cJSON.h"
#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define MAX_TYPES  1024   // the ECS allows as many component types
#define MAX_DEPTH  16     // nested structs; deeper means a description refers to itself

static const TypeInfo *types[MAX_TYPES];
static int type_count;

const char *Reflect_KindName(FieldKind kind) {
    static const char *const names[FIELD_KIND_COUNT] = {
        "bool", "i32", "u32", "f32", "vec2", "vec3", "vec4", "quat", "color",
        "string", "asset", "entity", "enum", "struct",
    };
    return (unsigned)kind < FIELD_KIND_COUNT ? names[kind] : "?";
}

// ---------- Registry ----------

const TypeInfo *Reflect_Find(const char *name) {
    if (!name) return NULL;
    for (int i = 0; i < type_count; i++) if (strcmp(types[i]->name, name) == 0) return types[i];
    return NULL;
}

bool Reflect_Register(const TypeInfo *t) {
    if (!t || !t->name) { Log_Error("Reflect_Register: a type with no name"); return false; }
    const TypeInfo *old = Reflect_Find(t->name);
    // The same type registered twice (say by the editor and a reloaded game module) is fine
    if (old) {
        if (old == t || old->size == t->size) return true;
        Log_Error("Reflect_Register: type name '%s' is already taken by another type", t->name);
        return false;
    }
    if (!Reflect_Validate(t)) { Log_Error("Reflect_Register: '%s' not registered", t->name); return false; }
    if (type_count >= MAX_TYPES) { Log_Error("Reflect_Register: too many types (%d)", MAX_TYPES); return false; }
    types[type_count++] = t;
    return true;
}

// ---------- Owned copies (types from code that can be unloaded) ----------

static char *dup_str(const char *s) {
    if (!s) return NULL;
    size_t n = strlen(s) + 1;
    char *d = malloc(n);
    if (d) memcpy(d, s, n);
    return d;
}

static bool same_text(const char *a, const char *b) {
    return (!a && !b) || (a && b && strcmp(a, b) == 0);
}

static bool same_layout(const TypeInfo *a, const TypeInfo *b, int depth) {
    if (a == b) return true;
    if (!a || !b || depth > MAX_DEPTH) return false;
    if (a->size != b->size || a->field_count != b->field_count || !same_text(a->name, b->name)) return false;
    for (int i = 0; i < a->field_count; i++) {
        const FieldInfo *x = &a->fields[i], *y = &b->fields[i];
        if (x->kind != y->kind || x->offset != y->offset || x->size != y->size || x->count != y->count ||
            !same_text(x->name, y->name) || x->enum_count != y->enum_count)
            return false;
        if (x->kind == FIELD_STRUCT && !same_layout(x->type, y->type, depth + 1)) return false;
    }
    return true;
}

bool Reflect_SameLayout(const TypeInfo *a, const TypeInfo *b) { return same_layout(a, b, 0); }

static bool same_everything(const TypeInfo *a, const TypeInfo *b) {
    if (!Reflect_SameLayout(a, b)) return false;
    for (int i = 0; i < a->field_count; i++) {
        const FieldInfo *x = &a->fields[i], *y = &b->fields[i];
        if (x->flags != y->flags || x->min != y->min || x->max != y->max || x->step != y->step || !same_text(x->tooltip, y->tooltip))
            return false;
        for (int k = 0; k < x->enum_count; k++) if (!same_text(x->enum_names[k], y->enum_names[k])) return false;
    }
    if (!a->defaults != !b->defaults) return false;
    return !a->defaults || memcmp(a->defaults, b->defaults, a->size) == 0;
}


static const TypeInfo *own_copy(const TypeInfo *t, int depth) {
    if (depth > MAX_DEPTH) return NULL;
    TypeInfo *c = calloc(1, sizeof *c);
    FieldInfo *fields = t->field_count ? calloc((size_t)t->field_count, sizeof *fields) : NULL;
    if (!c || (t->field_count && !fields)) { free(c); free(fields); return NULL; }
    *c = *t;
    c->name = dup_str(t->name);
    for (int i = 0; i < t->field_count; i++) {
        FieldInfo *f = &fields[i];
        *f = t->fields[i];
        f->name = dup_str(f->name);
        f->tooltip = dup_str(f->tooltip);
        if (f->enum_names && f->enum_count > 0) {
            const char **names = calloc((size_t)f->enum_count, sizeof *names);
            for (int k = 0; names && k < f->enum_count; k++) names[k] = dup_str(t->fields[i].enum_names[k]);
            f->enum_names = names;
        }
        if (f->kind == FIELD_STRUCT && f->type) f->type = Reflect_Own(f->type);
    }
    c->fields = fields;
    if (t->defaults) {
        void *d = malloc(t->size ? t->size : 1);
        if (d) memcpy(d, t->defaults, t->size);
        c->defaults = d;
    }
    return c;
}

// Copies live until the program ends: worlds made before a reload still point at them.
const TypeInfo *Reflect_Own(const TypeInfo *t) {
    if (!t || !t->name) { Log_Error("Reflect_Own: a type with no name"); return NULL; }
    if (!Reflect_Validate(t)) { Log_Error("Reflect_Own: '%s' not registered", t->name); return NULL; }
    for (int i = 0; i < type_count; i++) {
        if (strcmp(types[i]->name, t->name) != 0) continue;
        if (types[i] == t || same_everything(types[i], t)) return types[i];
        const TypeInfo *c = own_copy(t, 0);
        if (c) types[i] = c;                     // the new description replaces the old one
        return c;
    }
    if (type_count >= MAX_TYPES) { Log_Error("Reflect_Own: too many types (%d)", MAX_TYPES); return NULL; }
    const TypeInfo *c = own_copy(t, 0);
    if (c) types[type_count++] = c;
    return c;
}

int Reflect_Count(void) { return type_count; }

const TypeInfo *Reflect_At(int i) { return i >= 0 && i < type_count ? types[i] : NULL; }

const FieldInfo *Reflect_FindField(const TypeInfo *t, const char *name) {
    if (!t || !name) return NULL;
    for (int i = 0; i < t->field_count; i++)
        if (t->fields[i].name && strcmp(t->fields[i].name, name) == 0) return &t->fields[i];
    return NULL;
}

// ---------- Validation ----------

static bool ValidateType(const TypeInfo *t, int depth);

static bool ValidateField(const TypeInfo *t, const FieldInfo *f, int depth) {
    const char *tn = t->name, *fn = f->name ? f->name : "(no name)";
    bool ok = true;
    if (!f->name || !f->name[0]) { Log_Error("Reflect %s: a field has no name", tn); ok = false; }
    if ((unsigned)f->kind >= FIELD_KIND_COUNT) {
        Log_Error("Reflect %s.%s: unknown kind %d", tn, fn, (int)f->kind);
        return false;
    }
    if ((uint64_t)f->offset + f->size > t->size) {
        Log_Error("Reflect %s.%s: bytes %u..%u are outside the struct (%u bytes)",
                  tn, fn, f->offset, f->offset + f->size, t->size);
        ok = false;
    }
    if (f->count < 1) { Log_Error("Reflect %s.%s: count is 0", tn, fn); ok = false; }
    uint32_t elem = REFLECT_KIND_SIZE(f->kind);
    if (elem) {
        if ((uint64_t)elem * f->count != f->size) {
            Log_Error("Reflect %s.%s: %s x %u needs %u bytes, the field has %u",
                      tn, fn, Reflect_KindName(f->kind), f->count, elem * f->count, f->size);
            ok = false;
        }
    } else if (f->count != 1) {
        Log_Error("Reflect %s.%s: %s fields cannot be arrays", tn, fn, Reflect_KindName(f->kind));
        ok = false;
    }
    switch (f->kind) {
    case FIELD_STRING: case FIELD_ASSET:
        if (f->size < 1) { Log_Error("Reflect %s.%s: a string needs at least 1 byte", tn, fn); ok = false; }
        break;
    case FIELD_STRUCT:
        if (!f->type) { Log_Error("Reflect %s.%s: struct field has no type", tn, fn); ok = false; break; }
        if (f->type->size != f->size) {
            Log_Error("Reflect %s.%s: type %s is %u bytes, the field is %u", tn, fn,
                      f->type->name ? f->type->name : "?", f->type->size, f->size);
            ok = false;
        }
        if (!ValidateType(f->type, depth + 1)) ok = false;
        break;
    case FIELD_ENUM:
        if (!f->enum_names || f->enum_count < 1) {
            Log_Error("Reflect %s.%s: enum has no names", tn, fn);
            ok = false;
            break;
        }
        for (int i = 0; i < f->enum_count; i++)
            if (!f->enum_names[i]) { Log_Error("Reflect %s.%s: enum name %d is missing", tn, fn, i); ok = false; }
        break;
    default: break;
    }
    return ok;
}

static bool ValidateType(const TypeInfo *t, int depth) {
    if (!t) { Log_Error("Reflect: no type"); return false; }
    const char *tn = t->name ? t->name : "(no name)";
    if (depth > MAX_DEPTH) { Log_Error("Reflect %s: structs nested too deep (a loop?)", tn); return false; }
    bool ok = true;
    if (!t->name || !t->name[0]) { Log_Error("Reflect: a type has no name"); ok = false; }
    if (t->size == 0) { Log_Error("Reflect %s: size is 0", tn); ok = false; }
    if (t->field_count < 0 || (t->field_count > 0 && !t->fields)) {
        Log_Error("Reflect %s: bad field list", tn);
        return false;
    }
    TypeInfo named = *t;
    named.name = tn;
    for (int i = 0; i < t->field_count; i++) {
        const FieldInfo *f = &t->fields[i];
        if (!ValidateField(&named, f, depth)) ok = false;
        for (int j = 0; j < i && f->name; j++)
            if (t->fields[j].name && strcmp(t->fields[j].name, f->name) == 0) {
                Log_Error("Reflect %s: two fields are called '%s'", tn, f->name);
                ok = false;
            }
    }
    return ok;
}

bool Reflect_Validate(const TypeInfo *t) { return ValidateType(t, 0); }

void Reflect_SetDefaults(const TypeInfo *t, void *obj) {
    if (t->defaults) memcpy(obj, t->defaults, t->size);
    else memset(obj, 0, t->size);
}

// ---------- To JSON ----------

static cJSON *ObjectToJSON(const TypeInfo *t, const void *obj, ReflectEntityMap map, void *user, int depth);

static float GetF32(const unsigned char *p) { float v; memcpy(&v, p, sizeof v); return v; }

// A NaN or infinity would be written as null and refused on reading, so save 0 instead
static cJSON *FloatNumber(float v) { return cJSON_CreateNumber(isfinite(v) ? (double)v : 0.0); }

static cJSON *FloatArray(const unsigned char *p, int n) {
    cJSON *a = cJSON_CreateArray();
    for (int i = 0; a && i < n; i++) cJSON_AddItemToArray(a, FloatNumber(GetF32(p + 4 * i)));
    return a;
}

static cJSON *ElemToJSON(const FieldInfo *f, const unsigned char *p, ReflectEntityMap map, void *user, int depth) {
    switch (f->kind) {
    case FIELD_BOOL: return cJSON_CreateBool(*p != 0);   // read as a byte: any non-zero is true
    case FIELD_I32: { int32_t v; memcpy(&v, p, 4); return cJSON_CreateNumber(v); }
    case FIELD_U32: { uint32_t v; memcpy(&v, p, 4); return cJSON_CreateNumber(v); }
    case FIELD_F32: return FloatNumber(GetF32(p));
    case FIELD_VEC2: return FloatArray(p, 2);
    case FIELD_VEC3: return FloatArray(p, 3);
    case FIELD_VEC4: case FIELD_QUAT: return FloatArray(p, 4);
    case FIELD_COLOR: {
        cJSON *a = cJSON_CreateArray();
        for (int i = 0; a && i < 4; i++) cJSON_AddItemToArray(a, cJSON_CreateNumber(p[i]));
        return a;
    }
    case FIELD_STRING: case FIELD_ASSET: {
        // The array may be full with no terminator: never read past its end
        size_t n = 0;
        while (n < f->size && p[n]) n++;
        char *s = malloc(n + 1);
        if (!s) return NULL;
        memcpy(s, p, n);
        s[n] = '\0';
        cJSON *j = cJSON_CreateString(s);
        free(s);
        return j;
    }
    case FIELD_ENTITY: {
        uint32_t v; memcpy(&v, p, 4);
        return cJSON_CreateNumber(map ? map(v, user) : v);
    }
    case FIELD_ENUM: {
        int32_t v; memcpy(&v, p, 4);
        // A value with no name is kept as a number rather than lost
        if (f->enum_names && v >= 0 && v < f->enum_count && f->enum_names[v])
            return cJSON_CreateString(f->enum_names[v]);
        return cJSON_CreateNumber(v);
    }
    case FIELD_STRUCT: return ObjectToJSON(f->type, p, map, user, depth + 1);
    default: return NULL;
    }
}

static cJSON *ObjectToJSON(const TypeInfo *t, const void *obj, ReflectEntityMap map, void *user, int depth) {
    if (!t || depth > MAX_DEPTH) return NULL;
    cJSON *o = cJSON_CreateObject();
    if (!o) return NULL;
    for (int i = 0; i < t->field_count; i++) {
        const FieldInfo *f = &t->fields[i];
        if (f->flags & FIELD_TRANSIENT) continue;
        const unsigned char *p = (const unsigned char *)obj + f->offset;
        cJSON *v;
        if (f->count > 1) {
            uint32_t elem = REFLECT_KIND_SIZE(f->kind);
            v = cJSON_CreateArray();
            for (uint32_t k = 0; v && k < f->count; k++)
                cJSON_AddItemToArray(v, ElemToJSON(f, p + elem * k, map, user, depth));
        } else {
            v = ElemToJSON(f, p, map, user, depth);
        }
        if (v) cJSON_AddItemToObject(o, f->name, v);
    }
    return o;
}

cJSON *Reflect_ToJSON(const TypeInfo *t, const void *obj, ReflectEntityMap map, void *user) {
    if (!t || !obj) return NULL;
    return ObjectToJSON(t, obj, map, user, 0);
}

// ---------- From JSON ----------

static bool ObjectFromJSON(const TypeInfo *t, void *obj, const cJSON *json, ReflectEntityMap map, void *user, int depth);

static bool FiniteNumber(const cJSON *j, double *out) {
    if (!cJSON_IsNumber(j) || !isfinite(j->valuedouble)) return false;
    *out = j->valuedouble;
    return true;
}

// n finite numbers that fit a float; all or nothing, so a bad vector leaves the old one
static bool ReadFloats(const cJSON *j, unsigned char *p, int n) {
    if (!cJSON_IsArray(j) || cJSON_GetArraySize(j) != n) return false;
    float v[4];
    for (int i = 0; i < n; i++) {
        double d;
        if (!FiniteNumber(cJSON_GetArrayItem(j, i), &d) || fabs(d) > FLT_MAX) return false;
        v[i] = (float)d;
    }
    memcpy(p, v, (size_t)n * sizeof(float));
    return true;
}

// Whole numbers out of range are clamped to the nearest value the field can hold
static double Clamp(double d, double lo, double hi) { return d < lo ? lo : d > hi ? hi : d; }

// Reads one element. False = the JSON value is of the wrong kind (nothing written).
static bool ElemFromJSON(const TypeInfo *t, const FieldInfo *f, unsigned char *p, const cJSON *j,
                         ReflectEntityMap map, void *user, int depth) {
    double d;
    switch (f->kind) {
    case FIELD_BOOL:
        if (!cJSON_IsBool(j)) return false;
        { bool b = cJSON_IsTrue(j); memcpy(p, &b, sizeof b); }
        return true;
    case FIELD_I32: {
        if (!FiniteNumber(j, &d)) return false;
        double c = Clamp(d, (double)INT32_MIN, (double)INT32_MAX);
        if (c != d) Log_Error("Reflect %s.%s: %g out of range, clamped", t->name, f->name, d);
        int32_t v = (int32_t)c;
        memcpy(p, &v, 4);
        return true;
    }
    case FIELD_U32: {
        if (!FiniteNumber(j, &d)) return false;
        double c = Clamp(d, 0.0, (double)UINT32_MAX);
        if (c != d) Log_Error("Reflect %s.%s: %g out of range, clamped", t->name, f->name, d);
        uint32_t v = (uint32_t)c;
        memcpy(p, &v, 4);
        return true;
    }
    case FIELD_F32: {
        if (!FiniteNumber(j, &d) || fabs(d) > FLT_MAX) return false;
        float v = (float)d;
        memcpy(p, &v, 4);
        return true;
    }
    case FIELD_VEC2: return ReadFloats(j, p, 2);
    case FIELD_VEC3: return ReadFloats(j, p, 3);
    case FIELD_VEC4: case FIELD_QUAT: return ReadFloats(j, p, 4);
    case FIELD_COLOR: {
        if (!cJSON_IsArray(j) || cJSON_GetArraySize(j) != 4) return false;
        unsigned char c[4];
        for (int i = 0; i < 4; i++) {
            if (!FiniteNumber(cJSON_GetArrayItem(j, i), &d)) return false;
            c[i] = (unsigned char)lround(Clamp(d, 0.0, 255.0));
        }
        memcpy(p, c, 4);
        return true;
    }
    case FIELD_STRING: case FIELD_ASSET: {
        if (!cJSON_IsString(j) || !j->valuestring) return false;
        const char *s = j->valuestring;
        size_t n = strlen(s);
        if (n >= f->size) {
            n = f->size - 1;
            // Don't cut a UTF-8 character in half: back up to the start of the one cut off
            while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80) n--;
            Log_Error("Reflect %s.%s: text cut to %u bytes", t->name, f->name, (unsigned)n);
        }
        memcpy(p, s, n);
        memset(p + n, 0, f->size - n);   // the rest zero, so equal text means equal bytes
        return true;
    }
    case FIELD_ENTITY: {
        if (!FiniteNumber(j, &d) || d < 0 || d > (double)UINT32_MAX || d != floor(d)) return false;
        uint32_t v = (uint32_t)d;
        if (map) v = map(v, user);
        memcpy(p, &v, 4);
        return true;
    }
    case FIELD_ENUM: {
        int32_t v = -1;
        if (cJSON_IsString(j) && j->valuestring) {
            for (int i = 0; i < f->enum_count; i++)
                if (f->enum_names[i] && strcmp(f->enum_names[i], j->valuestring) == 0) { v = i; break; }
        } else if (FiniteNumber(j, &d) && d >= 0 && d < f->enum_count && d == floor(d)) {
            v = (int32_t)d;
        }
        if (v < 0) return false;
        memcpy(p, &v, 4);
        return true;
    }
    case FIELD_STRUCT:
        if (!cJSON_IsObject(j)) return false;
        return ObjectFromJSON(f->type, p, j, map, user, depth + 1);
    default: return false;
    }
}

static bool ObjectFromJSON(const TypeInfo *t, void *obj, const cJSON *json, ReflectEntityMap map, void *user, int depth) {
    if (!t || !obj || !cJSON_IsObject(json)) return false;
    if (depth > MAX_DEPTH) { Log_Error("Reflect %s: structs nested too deep", t->name); return false; }
    for (int i = 0; i < t->field_count; i++) {
        const FieldInfo *f = &t->fields[i];
        if (f->flags & FIELD_TRANSIENT) continue;
        const cJSON *j = cJSON_GetObjectItemCaseSensitive(json, f->name);
        if (!j) continue;   // missing: keep the value it has
        unsigned char *p = (unsigned char *)obj + f->offset;
        if (f->count > 1) {
            if (!cJSON_IsArray(j)) {
                Log_Error("Reflect %s.%s: expected an array of %u", t->name, f->name, f->count);
                continue;
            }
            // A shorter array fills the start; extra elements are ignored
            uint32_t elem = REFLECT_KIND_SIZE(f->kind), k = 0;
            for (const cJSON *e = j->child; e && k < f->count; e = e->next, k++)
                if (!ElemFromJSON(t, f, p + elem * k, e, map, user, depth))
                    Log_Error("Reflect %s.%s[%u]: wrong kind of value for %s", t->name, f->name, k,
                              Reflect_KindName(f->kind));
        } else if (!ElemFromJSON(t, f, p, j, map, user, depth)) {
            Log_Error("Reflect %s.%s: wrong kind of value for %s", t->name, f->name, Reflect_KindName(f->kind));
        }
    }
    return true;
}

bool Reflect_FromJSON(const TypeInfo *t, void *obj, const cJSON *json, ReflectEntityMap map, void *user) {
    return ObjectFromJSON(t, obj, json, map, user, 0);
}
