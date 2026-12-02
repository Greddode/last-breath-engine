#include "editor.h"

// Undo history: a list of terrain edits and a position in it. A new edit after some undos
// drops the undone ones (they can no longer be redone). Old edits are dropped once the list
// holds too many or too much memory.

#define MAX_STEPS  256
#define MAX_BYTES  (512 << 20)

static TerrainUndo *steps[MAX_STEPS];
static int count;      // edits held
static int pos;        // edits currently applied (count - pos can be redone)

static int total_bytes(void) {
    long long b = 0;
    for (int i = 0; i < count; i++) b += Terrain_UndoBytes(steps[i]);
    return b > 0x7fffffff ? 0x7fffffff : (int)b;
}

static void drop_oldest(void) {
    Terrain_FreeUndo(steps[0]);
    for (int i = 1; i < count; i++) steps[i - 1] = steps[i];
    count--; pos--;
}

void History_Push(TerrainUndo *u) {
    if (!u) return;
    while (count > pos) Terrain_FreeUndo(steps[--count]);
    if (count == MAX_STEPS) drop_oldest();
    steps[count++] = u;
    pos = count;
    while (count > 1 && total_bytes() > MAX_BYTES) drop_oldest();
}

void History_Clear(void) {
    for (int i = 0; i < count; i++) Terrain_FreeUndo(steps[i]);
    count = pos = 0;
}

bool History_CanUndo(void) { return pos > 0; }
bool History_CanRedo(void) { return pos < count; }

bool History_Undo(void) {
    if (!ed.terrain || pos == 0) return false;
    Terrain_Undo(ed.terrain, steps[--pos]);
    ed.dirty = true;
    return true;
}

bool History_Redo(void) {
    if (!ed.terrain || pos == count) return false;
    Terrain_Redo(ed.terrain, steps[pos++]);
    ed.dirty = true;
    return true;
}
