/* Coop Middle M10: manifest hashing, codec, compare policy. No network. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "game/coop_manifest.h"

#define CHECK(c, m) \
    do { \
        if (!(c)) { \
            fprintf(stderr, "FAIL line %d: %s\n", __LINE__, m); \
            return 1; \
        } \
    } while (0)

static void wfile(const char* path, int seed, long len)
{
    FILE* f = fopen(path, "wb");
    long i;

    for (i = 0; i < len; i++) {
        fputc((int)((seed * 131 + i * 17 + (i >> 9)) & 0xFF), f);
    }
    fclose(f);
}

int main(void)
{
    char d[64], p[200];
    CoopManifest a, b, c, dec;
    CoopManifestDiff diff;
    unsigned char wire[COOP_MANIFEST_MAX_WIRE];
    uint32_t sz, crc1, crc2;
    size_t n;
    char txt[300];

    CHECK(coop_crc32_update(0, "123456789", 9) == 0xCBF43926u, "crc32 vector");

    snprintf(d, sizeof(d), "/tmp/arc_mf_t_%d", (int)getpid());
    snprintf(p, sizeof(p), "mkdir -p %s/Modules", d);
    CHECK(system(p) == 0, "mkdir");
    snprintf(p, sizeof(p), "%s/ArcanumA_Rules.dat", d);
    wfile(p, 1, 3000);
    snprintf(p, sizeof(p), "%s/ArcanumA_Language.dat", d);
    wfile(p, 9, 3000);
    snprintf(p, sizeof(p), "%s/Arcanum.exe", d);
    wfile(p, 7, 2000);
    snprintf(p, sizeof(p), "%s/Modules/Arcanum.dat", d);
    wfile(p, 2, 6 * 1024 * 1024); /* sampled path */
    snprintf(p, sizeof(p), "%s/Modules/Arcanum.patch1", d);
    wfile(p, 3, 4000);

    coop_manifest_build(&a, d, "Arcanum");
    CHECK(a.count == 3, "rules + module dat + patch1 (language/exe not hashed)");
    CHECK(strcmp(a.files[0].name, "ArcanumA_Rules.dat") == 0, "rules name");
    CHECK(strcmp(a.files[2].name, "Arcanum.patch1") == 0, "patch name");

    /* the sampled hash sees a change in a sampled block and in the size */
    snprintf(p, sizeof(p), "%s/Modules/Arcanum.dat", d);
    CHECK(coop_manifest_hash_file(p, &sz, &crc1) && sz == 6u * 1024 * 1024, "hash big");
    {
        FILE* f = fopen(p, "r+b");
        fseek(f, 100, SEEK_SET); /* first MB edge */
        fputc(0x5A, f);
        fclose(f);
    }
    CHECK(coop_manifest_hash_file(p, &sz, &crc2) && crc1 != crc2, "edge change seen");
    {
        FILE* f = fopen(p, "ab");
        fputc(1, f);
        fclose(f);
    }
    CHECK(coop_manifest_hash_file(p, &sz, &crc1) && crc1 != crc2, "size change seen");
    CHECK(!coop_manifest_hash_file("/nonexistent/x.dat", &sz, &crc1), "missing file");

    /* cache: same result until cleared */
    coop_manifest_build(&b, d, "Arcanum");
    CHECK(memcmp(&a, &b, sizeof(a)) == 0, "cached build equal");
    coop_manifest_cache_clear();
    coop_manifest_build(&b, d, "Arcanum");
    CHECK(b.files[1].crc != a.files[1].crc, "rebuild sees the change");

    /* codec */
    n = coop_manifest_encode(&b, wire, sizeof(wire));
    CHECK(n == COOP_MANIFEST_HEAD + 3 * COOP_MANIFEST_ENTRY, "wire size");
    CHECK(coop_manifest_decode(wire, n, &dec) && dec.count == 3 && memcmp(&dec, &b, sizeof(b)) == 0, "round trip");
    CHECK(!coop_manifest_decode(wire, n - 1, &dec), "truncated");
    CHECK(!coop_manifest_decode(wire, 5, &dec), "tiny");
    wire[0] ^= 1;
    CHECK(!coop_manifest_decode(wire, n, &dec), "bad magic");
    wire[0] ^= 1;
    wire[4] = 99; /* count too big */
    CHECK(!coop_manifest_decode(wire, n, &dec), "bad count");
    CHECK(coop_manifest_encode(&b, wire, 10) == 0, "small cap");

    /* compare / verdict */
    c = b;
    CHECK(coop_manifest_compare(&b, &c, &diff) == 0 && coop_manifest_verdict(&diff, COOP_DATACHECK_STRICT) == 0, "same");
    c.files[1].crc ^= 1;
    CHECK(coop_manifest_compare(&b, &c, &diff) == 1 && diff.n_differ == 1, "one differs");
    CHECK(strcmp(diff.differ[0], "Arcanum.dat") == 0, "names it");
    CHECK(coop_manifest_verdict(&diff, COOP_DATACHECK_WARN) == 1, "warn mode warns");
    CHECK(coop_manifest_verdict(&diff, COOP_DATACHECK_STRICT) == 2, "strict refuses");
    CHECK(coop_manifest_verdict(&diff, COOP_DATACHECK_OFF) == 0, "off accepts");
    coop_manifest_diff_text(&diff, "Arcanum", "Arcanum", false, txt, sizeof(txt));
    CHECK(strstr(txt, "Different data files: Arcanum.dat") != NULL, "EN text");
    coop_manifest_diff_text(&diff, "Arcanum", "Arcanum", true, txt, sizeof(txt));
    CHECK(strstr(txt, "Отличаются файлы данных") != NULL, "RU text");
    c = b;
    snprintf(c.module, sizeof(c.module), "arcanum"); /* case only: same module */
    CHECK(coop_manifest_compare(&b, &c, &diff) == 0, "module compare ignores case");
    snprintf(c.module, sizeof(c.module), "Buried");
    CHECK(coop_manifest_compare(&b, &c, &diff) == 1 && diff.module_differs, "module differs");
    CHECK(coop_manifest_verdict(&diff, COOP_DATACHECK_WARN) == 2, "module mismatch refuses even in warn");
    CHECK(coop_manifest_verdict(&diff, COOP_DATACHECK_OFF) == 0, "off ignores module");
    c = b;
    c.count = 2; /* client lacks the patch */
    CHECK(coop_manifest_compare(&b, &c, &diff) == 1 && diff.n_missing == 1, "missing file");
    c = b;
    c.count = 3;
    snprintf(c.files[2].name, COOP_MANIFEST_NAME, "Extra.dat"); /* client-only extras are fine, host file then missing */
    CHECK(coop_manifest_compare(&b, &c, &diff) == 1, "renamed counts as missing only");
    CHECK(coop_manifest_mode_parse("STRICT", 0) == COOP_DATACHECK_STRICT && coop_manifest_mode_parse("x", 1) == 1
            && coop_manifest_mode_parse("off", 1) == 0 && coop_manifest_mode_parse(NULL, 2) == 2,
        "mode parse");

    snprintf(p, sizeof(p), "rm -rf %s", d);
    (void)system(p);
    printf("coop_manifest_test: PASS\n");
    return 0;
}
