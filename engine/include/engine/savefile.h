#ifndef ENGINE_SAVEFILE_H
#define ENGINE_SAVEFILE_H
#include <stdbool.h>
#include <stdint.h>
#include "engine/bytes.h"

// A save file is a list of SECTIONS, each a 4-letter tag, a length, and that many bytes:
//
//     "LBSV"  u32 file version
//     "META"  u32 length  ...bytes...
//     "EDIT"  u32 length  ...bytes...
//
// Each part of a game writes its own section. A reader looks sections up by tag, so a
// section it doesn't know is skipped, and a missing one is simply not found: older and
// newer saves keep loading. Put a version number at the start of each section's bytes.
//
// Writing goes to "<path>.tmp" first. Only when that file is complete is the old save renamed
// to "<path>.bak" and the new one put in its place, so a crash mid-save never destroys a world.

typedef struct SaveFile SaveFile;

// ---------- Writing ----------
SaveFile   *SaveFile_Create(void);
// Start a section. 'max_bytes' is the most it will hold: the writer refuses anything beyond.
ByteWriter *SaveFile_BeginSection(SaveFile *sf, const char tag[4], int max_bytes);
bool        SaveFile_EndSection(SaveFile *sf);         // false if the section overflowed
bool        SaveFile_Write(SaveFile *sf, const char *path);
void        SaveFile_Free(SaveFile *sf);

// ---------- Reading ----------
SaveFile   *SaveFile_Load(const char *path);           // NULL if missing or not a save file
bool        SaveFile_Find(const SaveFile *sf, const char tag[4], ByteReader *out);

// Make sure a folder exists (and its parents). False on failure.
bool        SaveFile_MakeFolder(const char *path);

#endif
