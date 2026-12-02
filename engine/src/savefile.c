#include "engine/savefile.h"
#include "engine/log.h"
#include <raylib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SAVEFILE_MAGIC    "LBSV"
#define SAVEFILE_VERSION  1
#define HEADER_BYTES      8          // magic + version
#define SECTION_HEADER    8          // tag + length
#define MAX_SECTIONS      64
#define MAX_FILE_BYTES    (512 << 20) // refuse anything over 512 MB: not one of ours

struct SaveFile {
    uint8_t   *data;
    int        len, cap;

    // Writing: the section being filled
    ByteWriter w;
    int        section_start;        // where its header begins
    bool       in_section;

    // Reading: where each section is
    int        count;
    char       tags[MAX_SECTIONS][4];
    int        offset[MAX_SECTIONS], length[MAX_SECTIONS];
};

static void PutU32At(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

static uint32_t GetU32At(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static bool Reserve(SaveFile *sf, int more) {
    if (more < 0 || (long long)sf->len + more > MAX_FILE_BYTES) return false;
    if (sf->len + more <= sf->cap) return true;
    int cap = sf->cap ? sf->cap : 4096;
    while (cap < sf->len + more) cap *= 2;
    uint8_t *bigger = realloc(sf->data, (size_t)cap);
    if (!bigger) return false;
    sf->data = bigger;
    sf->cap  = cap;
    return true;
}

// ---------- Writing ----------

SaveFile *SaveFile_Create(void) {
    SaveFile *sf = calloc(1, sizeof(SaveFile));
    if (!sf || !Reserve(sf, HEADER_BYTES)) { free(sf); return NULL; }
    memcpy(sf->data, SAVEFILE_MAGIC, 4);
    PutU32At(sf->data + 4, SAVEFILE_VERSION);
    sf->len = HEADER_BYTES;
    return sf;
}

ByteWriter *SaveFile_BeginSection(SaveFile *sf, const char tag[4], int max_bytes) {
    static ByteWriter dead = { NULL, 0, 0, false };          // writes into nothing, harmlessly
    if (sf->in_section || !Reserve(sf, SECTION_HEADER + max_bytes)) {
        Log_Error("Save: could not start section %.4s", tag);
        dead.ok = false;
        return &dead;
    }
    sf->section_start = sf->len;
    memcpy(sf->data + sf->len, tag, 4);
    sf->len += SECTION_HEADER;                                // the length is filled in at the end
    sf->w = Bytes_Writer(sf->data + sf->len, max_bytes);
    sf->in_section = true;
    return &sf->w;
}

bool SaveFile_EndSection(SaveFile *sf) {
    if (!sf->in_section) return false;
    sf->in_section = false;
    if (!sf->w.ok) {                                          // overflowed: leave the section out
        Log_Error("Save: section %.4s overflowed; left out", (const char *)(sf->data + sf->section_start));
        sf->len = sf->section_start;
        return false;
    }
    PutU32At(sf->data + sf->section_start + 4, (uint32_t)sf->w.len);
    sf->len += sf->w.len;
    return true;
}

bool SaveFile_Write(SaveFile *sf, const char *path) {
    char tmp[512], bak[512];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    snprintf(bak, sizeof bak, "%s.bak", path);

    FILE *f = fopen(tmp, "wb");
    if (!f) { Log_Error("Save: cannot write %s", tmp); return false; }
    bool ok = fwrite(sf->data, 1, (size_t)sf->len, f) == (size_t)sf->len;
    ok = (fflush(f) == 0) && ok;
    ok = (fclose(f) == 0) && ok;
    if (!ok) { Log_Error("Save: writing %s failed (disk full?)", tmp); remove(tmp); return false; }

    // The new file is complete. Now swap it in: old -> .bak, new -> the real name.
    // (rename() on Windows will not replace an existing file, hence the removes first.)
    remove(bak);
    rename(path, bak);                                       // fails harmlessly on the first save
    if (rename(tmp, path) != 0) {
        Log_Error("Save: could not rename %s", tmp);
        rename(bak, path);                                    // put the old save back
        return false;
    }
    return true;
}

void SaveFile_Free(SaveFile *sf) {
    if (!sf) return;
    free(sf->data);
    free(sf);
}

// ---------- Reading ----------

SaveFile *SaveFile_Load(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size < HEADER_BYTES || size > MAX_FILE_BYTES) { fclose(f); Log_Error("Save: %s has a bad size", path); return NULL; }

    SaveFile *sf = calloc(1, sizeof(SaveFile));
    if (!sf || !Reserve(sf, (int)size)) { fclose(f); free(sf); return NULL; }
    bool ok = fread(sf->data, 1, (size_t)size, f) == (size_t)size;
    fclose(f);
    sf->len = (int)size;
    if (!ok || memcmp(sf->data, SAVEFILE_MAGIC, 4) != 0) {
        Log_Error("Save: %s is not a save file", path);
        SaveFile_Free(sf);
        return NULL;
    }
    if (GetU32At(sf->data + 4) > SAVEFILE_VERSION) {
        Log_Error("Save: %s was made by a newer version of the game", path);
        SaveFile_Free(sf);
        return NULL;
    }

    // Index the sections. A section whose length runs past the end means the file is damaged.
    int pos = HEADER_BYTES;
    while (pos + SECTION_HEADER <= sf->len && sf->count < MAX_SECTIONS) {
        uint32_t n = GetU32At(sf->data + pos + 4);
        if (n > (uint32_t)(sf->len - pos - SECTION_HEADER)) {
            Log_Error("Save: %s is damaged after %d bytes; reading what came before", path, pos);
            break;
        }
        memcpy(sf->tags[sf->count], sf->data + pos, 4);
        sf->offset[sf->count] = pos + SECTION_HEADER;
        sf->length[sf->count] = (int)n;
        sf->count++;
        pos += SECTION_HEADER + (int)n;
    }
    return sf;
}

bool SaveFile_Find(const SaveFile *sf, const char tag[4], ByteReader *out) {
    for (int i = 0; i < sf->count; i++) {
        if (memcmp(sf->tags[i], tag, 4) != 0) continue;
        *out = Bytes_Reader(sf->data + sf->offset[i], sf->length[i]);
        return true;
    }
    return false;
}

bool SaveFile_MakeFolder(const char *path) {
    if (DirectoryExists(path)) return true;
    return MakeDirectory(path) == 0 && DirectoryExists(path);
}
