#include "editor.h"

// The selected entities, shared by every panel. The first one is the "primary": the one
// the Inspector shows and the gizmo sits on.

#define SELECTION_MAX 1024

static Entity sel[SELECTION_MAX];
static int    sel_count;

int    Selection_Count(void)     { return sel_count; }
Entity Selection_Get(int i)      { return i >= 0 && i < sel_count ? sel[i] : ENTITY_NULL; }
Entity Selection_Primary(void)   { return sel_count ? sel[0] : ENTITY_NULL; }
void   Selection_Clear(void)     { sel_count = 0; }

bool Selection_Has(Entity e) {
    for (int i = 0; i < sel_count; i++) if (sel[i] == e) return true;
    return false;
}

void Selection_Add(Entity e) {
    if (!e || Selection_Has(e) || sel_count == SELECTION_MAX) return;
    sel[sel_count++] = e;
}

void Selection_Set(Entity e) {
    sel_count = 0;
    Selection_Add(e);
}

void Selection_Remove(Entity e) {
    for (int i = 0; i < sel_count; i++)
        if (sel[i] == e) { for (int k = i + 1; k < sel_count; k++) sel[k - 1] = sel[k]; sel_count--; return; }
}

void Selection_Toggle(Entity e) {
    if (Selection_Has(e)) Selection_Remove(e); else Selection_Add(e);
}

void Selection_Validate(void) {
    int n = 0;
    for (int i = 0; i < sel_count; i++) if (ed.world && World_IsAlive(ed.world, sel[i])) sel[n++] = sel[i];
    sel_count = n;
}

// The selected entities with none under another selected one (what to move, copy or delete)
int Selection_Roots(Entity *out, int max) {
    int n = 0;
    for (int i = 0; i < sel_count && n < max; i++) {
        bool under = false;
        for (int k = 0; k < sel_count && !under; k++)
            if (k != i && Scene_IsAncestor(ed.world, sel[k], sel[i])) under = true;
        if (!under) out[n++] = sel[i];
    }
    return n;
}
