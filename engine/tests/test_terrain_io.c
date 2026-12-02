// Terrain files: JSON + raw sidecars, the old binary form, and damaged input.
// Runs without a window: Terrain_Create/Load/Save never touch the GPU.
#include "test.h"
#include "engine/terrain.h"
#include "engine/savefile.h"
#include "engine/log.h"
#include <raylib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char dir[256];
static int errors_logged;

static void count_errors(bool is_error, const char *text, void *user) {
    (void)text; (void)user;
    if (is_error) errors_logged++;
}

static const char *P(const char *name) {
    static char buf[4][512];
    static int k;
    k = (k + 1) % 4;
    snprintf(buf[k], sizeof buf[k], "%s/%s", dir, name);
    return buf[k];
}

static Terrain *make_sample(void) {
    Terrain *t = Terrain_Create(64, 1.5f);
    for (int z = 0; z <= 64; z++)
        for (int x = 0; x <= 64; x++) {
            Terrain_SetSample(t, x, z, (float)(x * 0.25 - z * 0.125 + (x * z % 7) * 0.001));
            Terrain_SetSplat(t, x, z, (Color){ (unsigned char)(x * 3), (unsigned char)(z * 2), 10, 5 });
        }
    Terrain_SetLayerTint(t, 2, (Color){ 1, 2, 3, 4 });
    Terrain_SetLayer(t, 3, (Texture2D){ 0 }, (Color){ 9, 8, 7, 6 }, 0.75f);
    return t;
}

static bool same(const Terrain *a, const Terrain *b) {
    if (Terrain_Cells(a) != Terrain_Cells(b) || Terrain_Spacing(a) != Terrain_Spacing(b)) return false;
    int n = Terrain_Cells(a) + 1;
    for (int z = 0; z < n; z++)
        for (int x = 0; x < n; x++) {
            if (Terrain_GetSample(a, x, z) != Terrain_GetSample(b, x, z)) return false;
            Color p = Terrain_GetSplat(a, x, z), q = Terrain_GetSplat(b, x, z);
            if (memcmp(&p, &q, sizeof p) != 0) return false;
        }
    for (int i = 0; i < TERRAIN_LAYERS; i++) {
        Color p = Terrain_LayerTint(a, i), q = Terrain_LayerTint(b, i);
        if (memcmp(&p, &q, sizeof p) != 0 || Terrain_LayerTiling(a, i) != Terrain_LayerTiling(b, i)) return false;
    }
    return true;
}

static void put_text(const char *path, const char *text) {
    FILE *f = fopen(path, "wb");
    fputs(text, f);
    fclose(f);
}

static long file_size(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    long s = ftell(f);
    fclose(f);
    return s;
}

static void copy_file(const char *from, const char *to, long len) {
    FILE *a = fopen(from, "rb"), *b = fopen(to, "wb");
    for (long i = 0; i < len; i++) { int c = fgetc(a); if (c == EOF) break; fputc(c, b); }
    fclose(a); fclose(b);
}

// Loading must fail, with an error logged, and not crash.
static bool fails(const char *path) {
    int before = errors_logged;
    Terrain *t = Terrain_Load(path);
    bool ok = t == NULL && errors_logged > before;
    Terrain_Free(t);
    return ok;
}

static const char *good_json =
    "{\"format\":2,\"cells\":64,\"spacing\":1.5,\"heights\":\"main.heights.raw\","
    "\"splat\":\"main.splat.raw\"}";

TEST(json_round_trip) {
    Terrain *t = make_sample();
    CHECK(Terrain_Save(t, P("main.terrain")));
    CHECK_EQ_INT(file_size(P("main.heights.raw")), 65 * 65 * 4);
    CHECK_EQ_INT(file_size(P("main.splat.raw")), 65 * 65 * 4);
    CHECK(file_size(P("main.terrain.tmp")) < 0);

    char *text = LoadFileText(P("main.terrain"));
    CHECK(text && text[0] == '{');
    CHECK(text && strstr(text, "\"heights\":\t\"main.heights.raw\""));
    UnloadFileText(text);

    Terrain *u = Terrain_Load(P("main.terrain"));
    CHECK(u != NULL);
    if (u) {
        CHECK(same(t, u));
        CHECK_NEAR(Terrain_HeightAt(u, 10.0f, 20.0f), Terrain_HeightAt(t, 10.0f, 20.0f), 0.0);
    }
    // Saving again over the same files works too.
    if (u) CHECK(Terrain_Save(u, P("main.terrain")));
    Terrain_Free(u);
    Terrain_Free(t);
}

TEST(legacy_binary_loads) {
    Terrain *t = make_sample();
    SaveFile *sf = SaveFile_Create();
    CHECK(Terrain_Write(t, sf));
    CHECK(SaveFile_Write(sf, P("old.terrain")));
    SaveFile_Free(sf);

    Terrain *u = Terrain_Load(P("old.terrain"));
    CHECK(u != NULL);
    if (u) {
        CHECK(same(t, u));
        // ...and re-saved as JSON.
        CHECK(Terrain_Save(u, P("old.terrain")));
        Terrain *v = Terrain_Load(P("old.terrain"));
        CHECK(v && same(t, v));
        Terrain_Free(v);
        CHECK(file_size(P("old.heights.raw")) == 65 * 65 * 4);
    }
    Terrain_Free(u);
    Terrain_Free(t);
}

TEST(layers_optional_and_leading_space) {
    Terrain *t = make_sample();
    CHECK(Terrain_Save(t, P("main.terrain")));
    char json[512];
    snprintf(json, sizeof json, " \n\t%s", good_json);
    put_text(P("bare.terrain"), json);
    Terrain *u = Terrain_Load(P("bare.terrain"));
    CHECK(u != NULL);
    if (u) {
        CHECK_NEAR(Terrain_GetSample(u, 5, 7), Terrain_GetSample(t, 5, 7), 0.0);
        CHECK_EQ_INT(Terrain_LayerTint(u, 2).r, 128);     // the default, since no layers were given
    }
    Terrain_Free(u);
    Terrain_Free(t);
}

TEST(bad_input_fails_cleanly) {
    Terrain *t = make_sample();
    CHECK(Terrain_Save(t, P("main.terrain")));
    Terrain_Free(t);
    long hsize = file_size(P("main.heights.raw"));

    // Truncated and oversized sidecars
    copy_file(P("main.heights.raw"), P("short.heights.raw"), hsize - 3);
    put_text(P("short.terrain"),
             "{\"format\":2,\"cells\":64,\"spacing\":1.5,\"heights\":\"short.heights.raw\",\"splat\":\"main.splat.raw\"}");
    CHECK(fails(P("short.terrain")));
    put_text(P("shorts.terrain"),
             "{\"format\":2,\"cells\":64,\"spacing\":1.5,\"heights\":\"main.heights.raw\",\"splat\":\"short.heights.raw\"}");
    CHECK(fails(P("shorts.terrain")));

    // Sizes that don't match the files
    put_text(P("big.terrain"),
             "{\"format\":2,\"cells\":96,\"spacing\":1.5,\"heights\":\"main.heights.raw\",\"splat\":\"main.splat.raw\"}");
    CHECK(fails(P("big.terrain")));
    put_text(P("odd.terrain"),
             "{\"format\":2,\"cells\":70,\"spacing\":1.5,\"heights\":\"main.heights.raw\",\"splat\":\"main.splat.raw\"}");
    CHECK(fails(P("odd.terrain")));
    put_text(P("huge.terrain"),
             "{\"format\":2,\"cells\":1e12,\"spacing\":1.5,\"heights\":\"main.heights.raw\",\"splat\":\"main.splat.raw\"}");
    CHECK(fails(P("huge.terrain")));
    put_text(P("neg.terrain"),
             "{\"format\":2,\"cells\":-64,\"spacing\":1.5,\"heights\":\"main.heights.raw\",\"splat\":\"main.splat.raw\"}");
    CHECK(fails(P("neg.terrain")));
    put_text(P("spacing.terrain"),
             "{\"format\":2,\"cells\":64,\"spacing\":0,\"heights\":\"main.heights.raw\",\"splat\":\"main.splat.raw\"}");
    CHECK(fails(P("spacing.terrain")));

    // Missing sidecar, missing or unsafe names, wrong types
    put_text(P("missing.terrain"),
             "{\"format\":2,\"cells\":64,\"spacing\":1.5,\"heights\":\"nope.raw\",\"splat\":\"main.splat.raw\"}");
    CHECK(fails(P("missing.terrain")));
    put_text(P("noname.terrain"), "{\"format\":2,\"cells\":64,\"spacing\":1.5,\"splat\":\"main.splat.raw\"}");
    CHECK(fails(P("noname.terrain")));
    put_text(P("escape.terrain"),
             "{\"format\":2,\"cells\":64,\"spacing\":1.5,\"heights\":\"../main.heights.raw\",\"splat\":\"main.splat.raw\"}");
    CHECK(fails(P("escape.terrain")));
    put_text(P("type.terrain"),
             "{\"format\":2,\"cells\":64,\"spacing\":1.5,\"heights\":\"main.heights.raw\",\"heights_type\":\"f16\","
             "\"splat\":\"main.splat.raw\"}");
    CHECK(fails(P("type.terrain")));

    // Format and layers
    put_text(P("future.terrain"),
             "{\"format\":3,\"cells\":64,\"spacing\":1.5,\"heights\":\"main.heights.raw\",\"splat\":\"main.splat.raw\"}");
    CHECK(fails(P("future.terrain")));
    put_text(P("layers.terrain"),
             "{\"format\":2,\"cells\":64,\"spacing\":1.5,\"heights\":\"main.heights.raw\",\"splat\":\"main.splat.raw\","
             "\"layers\":[{\"tint\":[1,2,300,4],\"tiling\":1}]}");
    CHECK(fails(P("layers.terrain")));
    put_text(P("layers5.terrain"),
             "{\"format\":2,\"cells\":64,\"spacing\":1.5,\"heights\":\"main.heights.raw\",\"splat\":\"main.splat.raw\","
             "\"layers\":[{},{},{},{},{}]}");
    CHECK(fails(P("layers5.terrain")));
    put_text(P("layerobj.terrain"),
             "{\"format\":2,\"cells\":64,\"spacing\":1.5,\"heights\":\"main.heights.raw\",\"splat\":\"main.splat.raw\","
             "\"layers\":[7]}");
    CHECK(fails(P("layerobj.terrain")));

    // A NaN height in the sidecar
    copy_file(P("main.heights.raw"), P("nan.heights.raw"), hsize);
    {
        FILE *f = fopen(P("nan.heights.raw"), "r+b");
        fseek(f, 40, SEEK_SET);
        const unsigned char nan_le[4] = { 0, 0, 0xC0, 0x7F };
        fwrite(nan_le, 1, 4, f);
        fclose(f);
    }
    put_text(P("nan.terrain"),
             "{\"format\":2,\"cells\":64,\"spacing\":1.5,\"heights\":\"nan.heights.raw\",\"splat\":\"main.splat.raw\"}");
    CHECK(fails(P("nan.terrain")));

    // Garbage of every kind
    put_text(P("garbage1.terrain"), "{ this is not json");
    CHECK(fails(P("garbage1.terrain")));
    put_text(P("garbage2.terrain"), "{\"format\":\"two\"}");
    CHECK(fails(P("garbage2.terrain")));
    put_text(P("garbage3.terrain"), "{}");
    CHECK(fails(P("garbage3.terrain")));
    put_text(P("garbage4.terrain"), "random bytes, not a save file at all");
    CHECK(fails(P("garbage4.terrain")));
    put_text(P("empty.terrain"), "");
    CHECK(fails(P("empty.terrain")));
    CHECK(fails(P("does_not_exist.terrain")));

    // The good one still loads after all that.
    put_text(P("good.terrain"), good_json);
    Terrain *g = Terrain_Load(P("good.terrain"));
    CHECK(g != NULL);
    Terrain_Free(g);
}

int main(void) {
    SetTraceLogLevel(LOG_WARNING);
    snprintf(dir, sizeof dir, "test_terrain_io_tmp");
    SaveFile_MakeFolder(dir);
    Log_SetHook(count_errors, NULL);
    RUN(json_round_trip);
    RUN(legacy_binary_loads);
    RUN(layers_optional_and_leading_space);
    RUN(bad_input_fails_cleanly);
    Log_SetHook(NULL, NULL);
    // Clean up the folder (only files this test made live in it).
    FilePathList files = LoadDirectoryFiles(dir);
    for (unsigned i = 0; i < files.count; i++) remove(files.paths[i]);
    UnloadDirectoryFiles(files);
    remove(dir);
    return TEST_RESULT();
}
