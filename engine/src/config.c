#include "engine/config.h"
#include "engine/log.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void Config_Clear(Config *c) { memset(c, 0, sizeof *c); }

// Remove spaces from both ends, in place
static char *Trim(char *s) {
    while (*s && isspace((unsigned char)*s)) s++;
    char *end = s + strlen(s);
    while (end > s && isspace((unsigned char)end[-1])) *--end = '\0';
    return s;
}

static int Find(const Config *c, const char *key) {
    for (int i = 0; i < c->count; i++) if (strcmp(c->key[i], key) == 0) return i;
    return -1;
}

bool Config_Load(Config *c, const char *path) {
    Config_Clear(c);
    FILE *f = fopen(path, "r");
    if (!f) return false;
    char line[CONFIG_KEY_MAX + CONFIG_VALUE_MAX + 16];
    int number = 0;
    while (fgets(line, sizeof line, f)) {
        number++;
        char *hash = strchr(line, '#');
        if (hash) *hash = '\0';
        char *s = Trim(line);
        if (!*s) continue;
        char *eq = strchr(s, '=');
        if (!eq) { Log_Error("%s line %d: no '='", path, number); continue; }
        *eq = '\0';
        char *key = Trim(s), *value = Trim(eq + 1);
        if (!*key || strlen(key) >= CONFIG_KEY_MAX) { Log_Error("%s line %d: bad key", path, number); continue; }
        Config_Set(c, key, value);
    }
    fclose(f);
    return true;
}

bool Config_Save(const Config *c, const char *path, const char *header_comment) {
    char tmp[512];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "w");
    if (!f) { Log_Error("Could not write %s", tmp); return false; }
    if (header_comment) fprintf(f, "# %s\n", header_comment);
    for (int i = 0; i < c->count; i++) fprintf(f, "%s = %s\n", c->key[i], c->value[i]);
    bool ok = fclose(f) == 0;
    remove(path);                                   // Windows won't rename over a file
    if (ok) ok = rename(tmp, path) == 0;
    if (!ok) Log_Error("Could not save %s", path);
    return ok;
}

const char *Config_Get(const Config *c, const char *key, const char *fallback) {
    int i = Find(c, key);
    return i >= 0 ? c->value[i] : fallback;
}

int Config_GetInt(const Config *c, const char *key, int fallback, int min, int max) {
    const char *v = Config_Get(c, key, NULL);
    if (!v) return fallback;
    char *end;
    long n = strtol(v, &end, 10);
    if (end == v || *end) return fallback;          // not a whole number
    return n < min ? min : n > max ? max : (int)n;
}

float Config_GetFloat(const Config *c, const char *key, float fallback, float min, float max) {
    const char *v = Config_Get(c, key, NULL);
    if (!v) return fallback;
    char *end;
    float n = strtof(v, &end);
    if (end == v || *end || n != n) return fallback; // not a number (n != n catches NaN)
    return n < min ? min : n > max ? max : n;
}

bool Config_GetBool(const Config *c, const char *key, bool fallback) {
    const char *v = Config_Get(c, key, NULL);
    if (!v) return fallback;
    if (!strcmp(v, "1") || !strcmp(v, "true") || !strcmp(v, "yes") || !strcmp(v, "on"))  return true;
    if (!strcmp(v, "0") || !strcmp(v, "false") || !strcmp(v, "no") || !strcmp(v, "off")) return false;
    return fallback;
}

void Config_Set(Config *c, const char *key, const char *value) {
    if (strlen(key) >= CONFIG_KEY_MAX) return;
    int i = Find(c, key);
    if (i < 0) {
        if (c->count >= CONFIG_MAX_KEYS) { Log_Error("Config: too many keys"); return; }
        i = c->count++;
        snprintf(c->key[i], CONFIG_KEY_MAX, "%s", key);
    }
    snprintf(c->value[i], CONFIG_VALUE_MAX, "%s", value);
}

void Config_SetInt(Config *c, const char *key, int value) {
    char v[32]; snprintf(v, sizeof v, "%d", value); Config_Set(c, key, v);
}

void Config_SetFloat(Config *c, const char *key, float value) {
    char v[32]; snprintf(v, sizeof v, "%g", value); Config_Set(c, key, v);
}

void Config_SetBool(Config *c, const char *key, bool value) { Config_Set(c, key, value ? "1" : "0"); }
