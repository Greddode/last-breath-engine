#ifndef ENGINE_CONFIG_H
#define ENGINE_CONFIG_H
#include <stdbool.h>

// A small settings file: one "key = value" per line, '#' starts a comment.
//
//     # Last Breath settings
//     name = Greddode
//     fov = 70
//
// Load fills a table; the Get functions read it with a fallback for anything missing or
// unreadable, so an old or hand-edited file never breaks the game. Save writes the table back.
// Keys and values are plain text; the Get/Set helpers convert numbers and booleans.

#define CONFIG_MAX_KEYS  64
#define CONFIG_KEY_MAX   32
#define CONFIG_VALUE_MAX 128

typedef struct {
    char key[CONFIG_MAX_KEYS][CONFIG_KEY_MAX];
    char value[CONFIG_MAX_KEYS][CONFIG_VALUE_MAX];
    int  count;
} Config;

void        Config_Clear(Config *c);
bool        Config_Load(Config *c, const char *path);    // false if the file isn't there (c is cleared)
bool        Config_Save(const Config *c, const char *path, const char *header_comment);

const char *Config_Get(const Config *c, const char *key, const char *fallback);
int         Config_GetInt(const Config *c, const char *key, int fallback, int min, int max);
float       Config_GetFloat(const Config *c, const char *key, float fallback, float min, float max);
bool        Config_GetBool(const Config *c, const char *key, bool fallback);

void        Config_Set(Config *c, const char *key, const char *value);
void        Config_SetInt(Config *c, const char *key, int value);
void        Config_SetFloat(Config *c, const char *key, float value);
void        Config_SetBool(Config *c, const char *key, bool value);

#endif
