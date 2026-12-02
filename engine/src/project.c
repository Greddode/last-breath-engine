#include "engine/project.h"
#include "engine/savefile.h"
#include "engine/log.h"
#include "cJSON.h"
#include <raylib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void copy_str(char *dst, size_t cap, const char *src) {
    if (!src) src = "";
    snprintf(dst, cap, "%s", src);
}

static void strip_trailing_slash(char *s) {
    size_t n = strlen(s);
    while (n > 1 && (s[n - 1] == '/' || s[n - 1] == '\\')) s[--n] = '\0';
}

const char *Project_Path(const Project *p, const char *relative) {
    static char buf[4][PROJECT_PATH_MAX * 2];
    static int next;
    char *b = buf[next];
    next = (next + 1) % 4;
    snprintf(b, sizeof buf[0], "%s/%s", p->root, relative ? relative : "");
    return b;
}

static const char *json_str(cJSON *doc, const char *key, const char *fallback) {
    cJSON *v = cJSON_GetObjectItemCaseSensitive(doc, key);
    return cJSON_IsString(v) && v->valuestring ? v->valuestring : fallback;
}

static void json_set_str(cJSON *doc, const char *key, const char *value) {
    cJSON *v = cJSON_CreateString(value);
    if (!v) return;
    if (cJSON_GetObjectItemCaseSensitive(doc, key)) cJSON_ReplaceItemInObjectCaseSensitive(doc, key, v);
    else cJSON_AddItemToObject(doc, key, v);
}

static void json_set_num(cJSON *doc, const char *key, double value) {
    cJSON *v = cJSON_CreateNumber(value);
    if (!v) return;
    if (cJSON_GetObjectItemCaseSensitive(doc, key)) cJSON_ReplaceItemInObjectCaseSensitive(doc, key, v);
    else cJSON_AddItemToObject(doc, key, v);
}

bool Project_Open(Project *p, const char *folder) {
    memset(p, 0, sizeof *p);
    copy_str(p->root, sizeof p->root, folder);
    strip_trailing_slash(p->root);
    const char *path = Project_Path(p, PROJECT_FILE);
    if (!FileExists(path)) return false;
    char *text = LoadFileText(path);
    if (!text) return false;
    cJSON *doc = cJSON_Parse(text);
    UnloadFileText(text);
    if (!cJSON_IsObject(doc)) {
        Log_Error("Project: %s is not valid JSON", path);
        cJSON_Delete(doc);
        return false;
    }
    cJSON *fmt = cJSON_GetObjectItemCaseSensitive(doc, "format");
    if (cJSON_IsNumber(fmt) && fmt->valueint > PROJECT_FORMAT)
        Log_Error("Project: %s was made by a newer engine (format %d); some settings may be ignored", path, fmt->valueint);
    p->doc = doc;
    copy_str(p->name, sizeof p->name, json_str(doc, "name", "Untitled"));
    copy_str(p->version, sizeof p->version, json_str(doc, "version", "0.1.0"));
    copy_str(p->main_terrain, sizeof p->main_terrain, json_str(doc, "main_terrain", ""));
    Log_Info("Project: opened \"%s\" at %s", p->name, p->root);
    return true;
}

bool Project_Find(Project *p, const char *start_folder) {
    char dir[PROJECT_PATH_MAX];
    copy_str(dir, sizeof dir, start_folder);
    strip_trailing_slash(dir);
    for (int depth = 0; depth < 16 && dir[0]; depth++) {
        if (Project_Open(p, dir)) return true;
        char *slash = strrchr(dir, '/');
        char *bslash = strrchr(dir, '\\');
        if (bslash > slash) slash = bslash;
        if (!slash) break;
        if (slash == dir) { if (dir[1] == '\0') break; dir[1] = '\0'; continue; }   // up to "/"
        *slash = '\0';
    }
    memset(p, 0, sizeof *p);
    return false;
}

bool Project_Create(Project *p, const char *folder, const char *name) {
    memset(p, 0, sizeof *p);
    copy_str(p->root, sizeof p->root, folder);
    strip_trailing_slash(p->root);
    if (FileExists(Project_Path(p, PROJECT_FILE))) {
        Log_Error("Project: %s already has a project", p->root);
        return false;
    }
    static const char *subfolders[] = { "", "assets", "scenes", "terrain" };
    for (size_t i = 0; i < sizeof subfolders / sizeof *subfolders; i++)
        if (!SaveFile_MakeFolder(Project_Path(p, subfolders[i]))) {
            Log_Error("Project: could not make folder %s", Project_Path(p, subfolders[i]));
            return false;
        }
    p->doc = cJSON_CreateObject();
    if (!p->doc) return false;
    copy_str(p->name, sizeof p->name, name && name[0] ? name : "Untitled");
    copy_str(p->version, sizeof p->version, "0.1.0");
    p->main_terrain[0] = '\0';
    if (!Project_Save(p)) { Project_Close(p); return false; }
    Log_Info("Project: created \"%s\" at %s", p->name, p->root);
    return true;
}

bool Project_Save(Project *p) {
    if (!p->doc) p->doc = cJSON_CreateObject();
    if (!p->doc) return false;
    json_set_num(p->doc, "format", PROJECT_FORMAT);
    json_set_str(p->doc, "name", p->name);
    json_set_str(p->doc, "version", p->version);
    json_set_str(p->doc, "main_terrain", p->main_terrain);
    char *text = cJSON_Print(p->doc);
    if (!text) return false;
    bool ok = SaveFileText(Project_Path(p, PROJECT_FILE), text);
    cJSON_free(text);
    if (!ok) Log_Error("Project: could not write %s", Project_Path(p, PROJECT_FILE));
    return ok;
}

void Project_Close(Project *p) {
    cJSON_Delete(p->doc);
    memset(p, 0, sizeof *p);
}

const char *Project_GetString(const Project *p, const char *key, const char *fallback) {
    return p->doc ? json_str(p->doc, key, fallback) : fallback;
}

void Project_SetString(Project *p, const char *key, const char *value) {
    if (!p->doc) p->doc = cJSON_CreateObject();
    if (p->doc) json_set_str(p->doc, key, value ? value : "");
}
