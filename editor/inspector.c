#include "editor.h"
#include "raygui.h"
#include <raymath.h>
#include <stdio.h>
#include <string.h>

// The Inspector: the selected entity's components, drawn from their reflection data.
// Every field kind has an editor; each change becomes an undo step (dragging a number is
// one step however long it lasts). Add Component lists the types this world knows.

#define LABEL_W 0.38f
#define MAX_COMP_BYTES 4096

static float  scroll;
static bool   add_open;
static unsigned text_field;          // which text field is being typed in (by position)
static unsigned color_open;          // which colour field shows its picker

static unsigned pos_id(Rectangle r) { return ((unsigned)(r.x * 3) * 2654435761u) ^ ((unsigned)(r.y * 3) * 40503u) ^ 7u; }

static Color text_color(void) { return Ed_Color(TEXT_COLOR_NORMAL); }
static Color dim_color(void)  { return Ed_Color(TEXT_COLOR_DISABLED); }

static void pretty(const char *name, char *out, int cap) {
    // "first_child" -> "First child"
    int n = 0;
    for (int i = 0; name[i] && n < cap - 1; i++) {
        char c = name[i] == '_' ? ' ' : name[i];
        if (i == 0 && c >= 'a' && c <= 'z') c = (char)(c - 32);
        out[n++] = c;
    }
    out[n] = 0;
}

static bool vec_fields(Column *c, float *v, int n, const FieldInfo *f, Rectangle value) {
    (void)c;
    static const char *axis[] = { "X", "Y", "Z", "W" };
    static const Color axis_color[] = { { 220, 90, 80, 255 }, { 110, 200, 90, 255 }, { 90, 140, 240, 255 }, { 180, 180, 180, 255 } };
    bool changed = false;
    float step = f->step > 0 ? f->step : 0.01f;
    for (int i = 0; i < n; i++) {
        Rectangle part = Col_Split(value, n, i, 4);
        DrawRectangle((int)part.x, (int)part.y, 3, (int)part.height, axis_color[i]);
        (void)axis;
        Rectangle box = { part.x + 3, part.y, part.width - 3, part.height };
        changed |= Ed_DragFloat(box, &v[i], step, f->min, f->max, "%.2f");
    }
    return changed;
}

// One field (or one element of an array field). Returns true if it changed the value.
static bool field_editor(Column *c, const FieldInfo *f, void *p, const char *label, int depth);

static bool struct_fields(Column *c, const TypeInfo *t, void *obj, int depth) {
    bool changed = false;
    for (int i = 0; i < t->field_count; i++) {
        const FieldInfo *f = &t->fields[i];
        if (f->flags & FIELD_HIDDEN) continue;
        char label[64];
        pretty(f->name, label, sizeof label);
        for (int k = 0; k < (f->count > 1 ? (int)f->count : 1); k++) {
            char l[80];
            if (f->count > 1) snprintf(l, sizeof l, "%s %d", label, k); else snprintf(l, sizeof l, "%s", label);
            changed |= field_editor(c, f, (char *)obj + f->offset + (size_t)k * f->size, l, depth);
        }
    }
    return changed;
}

static bool field_editor(Column *c, const FieldInfo *f, void *p, const char *label, int depth) {
    if (f->kind == FIELD_STRUCT && f->type) {
        Rectangle h = Col_Row(c, ROW_H - 6);
        Ed_TextIn(label, (Rectangle){ h.x + depth * 12, h.y, h.width, h.height }, dim_color());
        return struct_fields(c, f->type, p, depth + 1);
    }
    Rectangle row = Col_Row(c, ROW_H);
    float lw = row.width * LABEL_W;
    Rectangle lab = { row.x + depth * 12, row.y, lw - depth * 12, row.height };
    Rectangle value = { row.x + lw, row.y, row.width - lw, row.height };
    Ed_TextIn(label, lab, text_color());
    if (f->tooltip && CheckCollisionPointRec(GetMousePosition(), lab))
        Ed_Text(f->tooltip, row.x, row.y - Ed_TextSize() - 2, Ed_Color(BORDER_COLOR_FOCUSED));
    if (f->flags & FIELD_READONLY) GuiDisable();
    bool changed = false;
    switch (f->kind) {
    case FIELD_BOOL: {
        bool b = *(bool *)p;
        GuiCheckBox((Rectangle){ value.x, value.y + 4, value.height - 8, value.height - 8 }, NULL, &b);
        if (b != *(bool *)p) { *(bool *)p = b; changed = true; }
        break;
    }
    case FIELD_I32: changed = Ed_DragInt(value, (int *)p, (int)f->min, (int)f->max); break;
    case FIELD_U32: {
        int v = (int)*(uint32_t *)p;
        if (Ed_DragInt(value, &v, f->min < f->max ? (int)f->min : 0, f->min < f->max ? (int)f->max : 0x7fffffff)) { *(uint32_t *)p = (uint32_t)(v < 0 ? 0 : v); changed = true; }
        break;
    }
    case FIELD_F32: {
        float *v = p;
        if (f->flags & FIELD_ANGLE) {
            float deg = *v * RAD2DEG;
            if (Ed_DragFloat(value, &deg, f->step > 0 ? f->step : 0.5f, f->min * RAD2DEG, f->max * RAD2DEG, "%.1f")) { *v = deg * DEG2RAD; changed = true; }
        } else {
            changed = Ed_DragFloat(value, v, f->step > 0 ? f->step : 0.01f, f->min, f->max, "%.3f");
        }
        break;
    }
    case FIELD_VEC2: changed = vec_fields(c, p, 2, f, value); break;
    case FIELD_VEC3: changed = vec_fields(c, p, 3, f, value); break;
    case FIELD_VEC4: changed = vec_fields(c, p, 4, f, value); break;
    case FIELD_QUAT: {
        // Shown as turns about X, Y and Z in degrees; written back only when one changes
        Quaternion q = *(Quaternion *)p;
        Vector3 e = Vector3Scale(QuaternionToEuler(q), RAD2DEG), e2 = e;
        FieldInfo deg = *f;
        deg.step = 0.5f; deg.min = deg.max = 0;
        if (vec_fields(c, &e2.x, 3, &deg, value) && memcmp(&e, &e2, sizeof e) != 0) {
            *(Quaternion *)p = QuaternionNormalize(QuaternionFromEuler(e2.x * DEG2RAD, e2.y * DEG2RAD, e2.z * DEG2RAD));
            changed = true;
        }
        break;
    }
    case FIELD_COLOR: {
        Color *col = p;
        unsigned id = pos_id(value);
        DrawRectangleRec(value, *col);
        DrawRectangleLinesEx(value, 1, Ed_Color(BORDER_COLOR_NORMAL));
        char hex[16];
        snprintf(hex, sizeof hex, "#%02X%02X%02X", col->r, col->g, col->b);
        Ed_TextIn(hex, (Rectangle){ value.x + 6, value.y, value.width, value.height }, (col->r + col->g + col->b) > 380 ? BLACK : WHITE);
        if (CheckCollisionPointRec(GetMousePosition(), value) && IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && !GuiIsLocked())
            color_open = color_open == id ? 0 : id;
        if (color_open == id) {
            Rectangle pick = Col_Row(c, 120);
            Color before = *col;
            GuiColorPicker((Rectangle){ pick.x + lw, pick.y, pick.width - lw - 30, pick.height }, NULL, col);
            col->a = before.a;
            changed = memcmp(&before, col, sizeof before) != 0;
        }
        break;
    }
    case FIELD_STRING:
    case FIELD_ASSET: {
        unsigned id = pos_id(value);
        bool editing = text_field == id;
        char before[512];
        int cap = (int)f->size < (int)sizeof before ? (int)f->size : (int)sizeof before;
        memcpy(before, p, (size_t)cap);
        Ed_TextBox(value, p, cap, &editing);
        if (editing) text_field = id; else if (text_field == id) text_field = 0;
        changed = memcmp(before, p, (size_t)cap) != 0;
        break;
    }
    case FIELD_ENUM: {
        int v = *(int *)p;
        char list[512] = "";
        for (int i = 0; i < f->enum_count; i++) {
            if (i) strncat(list, ";", sizeof list - strlen(list) - 1);
            strncat(list, f->enum_names[i], sizeof list - strlen(list) - 1);
        }
        if (v < 0 || v >= f->enum_count) v = 0;
        GuiComboBox(value, list, &v);
        if (v != *(int *)p) { *(int *)p = v; changed = true; }
        break;
    }
    case FIELD_ENTITY: {
        Entity *e = p;
        bool alive = *e && World_IsAlive(ed.world, *e);
        const char *name = !*e ? "(none)" : alive ? Scene_Name(ed.world, *e) : "(gone)";
        Rectangle txt = { value.x, value.y, value.width - 70, value.height };
        Ed_TextIn(name, (Rectangle){ txt.x + 4, txt.y, txt.width, txt.height }, alive ? text_color() : dim_color());
        if (GuiButton((Rectangle){ value.x + value.width - 66, value.y, 32, value.height }, "<")) {
            // Set it to the other selected entity (select the target, then Ctrl+click this one)
            Entity other = Selection_Count() > 1 ? Selection_Get(1) : ENTITY_NULL;
            if (other && other != *e) { *e = other; changed = true; }
        }
        if (GuiButton((Rectangle){ value.x + value.width - 32, value.y, 32, value.height }, "x") && *e) { *e = ENTITY_NULL; changed = true; }
        break;
    }
    case FIELD_STRUCT:
    default: break;
    }
    if (f->flags & FIELD_READONLY) { GuiEnable(); changed = false; }
    return changed;
}

static void add_component_list(Column *c, Entity e) {
    Rectangle row = Col_Row(c, ROW_H);
    if (GuiButton(row, add_open ? "Add component  ^" : "Add component  v")) add_open = !add_open;
    if (!add_open) return;
    int shown = 0;
    for (int i = 0; i < World_ComponentTypeCount(ed.world); i++) {
        ComponentId id = (ComponentId)i;
        const TypeInfo *t = World_ComponentType(ed.world, id);
        if (!t || World_Has(ed.world, e, id) || id == ed.ids.hierarchy || id == ed.ids.world_transform) continue;
        if (GuiButton(Col_Row(c, ROW_H), t->name)) { SceneEdit_AddComponent(e, id); add_open = false; return; }
        shown++;
    }
    if (!shown) Ed_TextIn("Nothing more to add", Col_Row(c, ROW_H), dim_color());
}

void Inspector_Panel(Rectangle area, void *user) {
    (void)user;
    if (!ed.world) return;
    Entity e = Selection_Primary();
    if (!e) {
        Ed_TextIn("Select something in the Scene panel or the viewport.", (Rectangle){ area.x, area.y, area.width, ROW_H }, dim_color());
        return;
    }
    if (CheckCollisionPointRec(GetMousePosition(), area) && !GuiIsLocked() && !Editor_TextEditing()) scroll -= GetMouseWheelMove() * 60;
    if (scroll < 0) scroll = 0;

    BeginScissorMode((int)area.x, (int)area.y, (int)area.width, (int)area.height);
    Column c = Col_Begin((Rectangle){ area.x, area.y - scroll, area.width - 4, area.height + scroll });
    if (Selection_Count() > 1) {
        char t[64];
        snprintf(t, sizeof t, "%d selected (showing the first)", Selection_Count());
        Ed_TextIn(t, Col_Row(&c, ROW_H - 6), dim_color());
    }
    ComponentId ids[64];
    int n = World_EntityComponents(ed.world, e, ids, 64);
    if (n > 64) n = 64;
    static unsigned char before[MAX_COMP_BYTES];
    for (int k = 0; k < n; k++) {
        ComponentId id = ids[k];
        const TypeInfo *t = World_ComponentType(ed.world, id);
        if (!t || id == ed.ids.hierarchy || id == ed.ids.world_transform) continue;
        void *data = World_GetRaw(ed.world, e, id);
        if (!data) continue;

        // Header with Remove
        Col_Gap(&c, 4);
        Rectangle h = Col_Row(&c, ROW_H - 4);
        DrawRectangleRec(h, Ed_Color(BASE_COLOR_NORMAL));
        Ed_TextIn(t->name, (Rectangle){ h.x + 6, h.y, h.width, h.height }, Ed_Color(BORDER_COLOR_FOCUSED));
        if (!SceneEdit_IsCore(id) && GuiButton((Rectangle){ h.x + h.width - 80, h.y, 80, h.height }, "Remove")) {
            SceneEdit_RemoveComponent(e, id);
            break;                                   // the list changed under us
        }
        bool fits = t->size <= MAX_COMP_BYTES;
        if (fits) memcpy(before, data, t->size);
        struct_fields(&c, t, data, 0);
        if (fits) History_Values(e, id, before, data, t->size);
    }
    Col_Gap(&c, 10);
    add_component_list(&c, e);
    EndScissorMode();
    float content = c.y - (area.y - scroll);
    if (scroll > content - 60) scroll = content - 60 > 0 ? content - 60 : 0;
}
