#include "editor.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Undo history: one list of steps and a position in it. A new step after some undos drops
// the undone ones. Old steps are dropped once the list holds too many or too much memory.
//
// Three kinds of step:
//   terrain    a brush stroke or import (the engine's TerrainUndo record)
//   values     component bytes before and after, for one or more (entity, component)
//              pairs. Edits made while one mouse press lasts (dragging a number, moving
//              with the gizmo) merge into one step.
//   world      a copy of the whole World before and after a change to its structure
//              (create, delete, duplicate, reparent, add or remove a component). Copies
//              keep entity handles, so value steps around them stay valid.

#define MAX_STEPS  256
#define MAX_BYTES  (512LL << 20)

typedef struct {
    Entity      entity;
    ComponentId component;
    unsigned    size;
    unsigned char *before, *after;
} ValueEdit;

typedef enum { STEP_TERRAIN, STEP_VALUES, STEP_WORLD } StepKind;

typedef struct {
    StepKind kind;
    char     label[32];
    TerrainUndo *terrain;
    ValueEdit *values; int value_count, value_cap; unsigned press;   // STEP_VALUES
    World *world_before, *world_after;                               // STEP_WORLD
    long long bytes;
} Step;

static Step steps[MAX_STEPS];
static int count;      // steps held
static int pos;        // steps currently applied (count - pos can be redone)
static unsigned press_id;           // counts left-mouse presses (merging)
static World *pending_before;       // History_BeginWorld .. History_EndWorld

static void free_step(Step *s) {
    if (s->terrain) Terrain_FreeUndo(s->terrain);
    for (int i = 0; i < s->value_count; i++) { free(s->values[i].before); free(s->values[i].after); }
    free(s->values);
    if (s->world_before) World_Destroy(s->world_before);
    if (s->world_after) World_Destroy(s->world_after);
    memset(s, 0, sizeof *s);
}

static long long total_bytes(void) {
    long long b = 0;
    for (int i = 0; i < count; i++) b += steps[i].kind == STEP_TERRAIN ? Terrain_UndoBytes(steps[i].terrain) : steps[i].bytes;
    return b;
}

static void drop_oldest(void) {
    free_step(&steps[0]);
    memmove(steps, steps + 1, (size_t)(count - 1) * sizeof *steps);
    memset(&steps[count - 1], 0, sizeof *steps);
    count--; pos--;
}

// Room for one more step at the end (drops redo steps and the oldest if full)
static Step *new_step(StepKind kind, const char *label) {
    while (count > pos) free_step(&steps[--count]);
    if (count == MAX_STEPS) drop_oldest();
    Step *s = &steps[count++];
    memset(s, 0, sizeof *s);
    s->kind = kind;
    snprintf(s->label, sizeof s->label, "%s", label ? label : "");
    pos = count;
    return s;
}

static void trim(void) { while (count > 1 && total_bytes() > MAX_BYTES) drop_oldest(); }

void History_Frame(void) {
    if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) press_id++;
}

void History_Push(TerrainUndo *u) {
    if (!u) return;
    new_step(STEP_TERRAIN, "Terrain")->terrain = u;
    trim();
}

void History_Values(Entity e, ComponentId c, const void *before, const void *after, unsigned size) {
    if (!size || memcmp(before, after, size) == 0) return;
    ed.dirty = true;
    Step *s = pos > 0 ? &steps[pos - 1] : NULL;
    bool merge = s && pos == count && s->kind == STEP_VALUES &&
                 ((s->press == press_id && IsMouseButtonDown(MOUSE_BUTTON_LEFT)) || Editor_TextEditing());   // one drag, or typing
    if (merge) {
        for (int i = 0; i < s->value_count; i++) {
            ValueEdit *v = &s->values[i];
            if (v->entity == e && v->component == c && v->size == size) { memcpy(v->after, after, size); return; }
        }
    } else {
        s = new_step(STEP_VALUES, "Change");
        s->press = press_id;
    }
    if (s->value_count == s->value_cap) {
        int cap = s->value_cap ? s->value_cap * 2 : 4;
        ValueEdit *nv = realloc(s->values, (size_t)cap * sizeof *nv);
        if (!nv) return;
        s->values = nv; s->value_cap = cap;
    }
    ValueEdit v = { e, c, size, malloc(size), malloc(size) };
    if (!v.before || !v.after) { free(v.before); free(v.after); return; }
    memcpy(v.before, before, size);
    memcpy(v.after, after, size);
    s->values[s->value_count++] = v;
    s->bytes += 2LL * size + (long long)sizeof v;
    trim();
}

void History_BeginWorld(void) {
    if (pending_before) World_Destroy(pending_before);
    pending_before = ed.world ? World_Clone(ed.world) : NULL;
}

void History_CancelWorld(void) {
    if (pending_before) World_Destroy(pending_before);
    pending_before = NULL;
}

void History_EndWorld(const char *label) {
    if (!pending_before || !ed.world) return;
    World *after = World_Clone(ed.world);
    if (!after) { World_Destroy(pending_before); pending_before = NULL; return; }
    Step *s = new_step(STEP_WORLD, label);
    s->world_before = pending_before;
    s->world_after = after;
    // A rough size: what the entities and their components take
    s->bytes = 2LL * (World_SlotCount(after) * 16LL);
    for (int i = 0; i < World_ComponentTypeCount(after); i++) {
        const TypeInfo *t = World_ComponentType(after, (ComponentId)i);
        if (t) s->bytes += 2LL * World_ComponentCount(after, (ComponentId)i) * (t->size + 8);
    }
    pending_before = NULL;
    ed.dirty = true;
    trim();
}

void History_Clear(void) {
    for (int i = 0; i < count; i++) free_step(&steps[i]);
    count = pos = 0;
    if (pending_before) World_Destroy(pending_before);
    pending_before = NULL;
}

bool History_CanUndo(void) { return pos > 0; }
bool History_CanRedo(void) { return pos < count; }

static void use_world(const World *w) {
    World *copy = World_Clone(w);
    if (!copy) return;
    World_Destroy(ed.world);
    ed.world = copy;
    Play_ApplyGameTypes(ed.world);       // the copy may predate a rebuild of the game
    Selection_Validate();
}

static void apply(Step *s, bool undo) {
    switch (s->kind) {
    case STEP_TERRAIN:
        if (!ed.terrain) return;
        if (undo) Terrain_Undo(ed.terrain, s->terrain); else Terrain_Redo(ed.terrain, s->terrain);
        break;
    case STEP_VALUES:
        for (int k = 0; k < s->value_count; k++) {
            ValueEdit *v = &s->values[undo ? s->value_count - 1 - k : k];
            void *data = World_GetRaw(ed.world, v->entity, v->component);
            if (data) memcpy(data, undo ? v->before : v->after, v->size);
        }
        break;
    case STEP_WORLD:
        use_world(undo ? s->world_before : s->world_after);
        break;
    }
    ed.dirty = true;
}

bool History_Undo(void) {
    if (pos == 0) return false;
    apply(&steps[--pos], true);
    return true;
}

bool History_Redo(void) {
    if (pos == count) return false;
    apply(&steps[pos++], false);
    return true;
}

const char *History_UndoLabel(void) { return pos > 0 ? steps[pos - 1].label : ""; }
const char *History_RedoLabel(void) { return pos < count ? steps[pos].label : ""; }
