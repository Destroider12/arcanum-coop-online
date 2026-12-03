#include "game/coop_manifest.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static uint32_t crc_table[256];
static bool crc_ready;

static void crc_init(void)
{
    uint32_t i;
    int k;

    for (i = 0; i < 256; i++) {
        uint32_t c = i;

        for (k = 0; k < 8; k++) {
            c = (c & 1u) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        }
        crc_table[i] = c;
    }
    crc_ready = true;
}

uint32_t coop_crc32_update(uint32_t crc, const void* data, size_t len)
{
    const unsigned char* p = (const unsigned char*)data;
    size_t i;

    if (!crc_ready) {
        crc_init();
    }
    crc = ~crc;
    for (i = 0; i < len; i++) {
        crc = crc_table[(crc ^ p[i]) & 0xFFu] ^ (crc >> 8);
    }
    return ~crc;
}

#define SAMPLE_EDGE (1024u * 1024u)
#define SAMPLE_BLOCK (64u * 1024u)
#define SAMPLE_COUNT 32u

static bool hash_range(FILE* f, uint64_t off, size_t len, uint32_t* crc)
{
    static unsigned char buf[SAMPLE_BLOCK];

    if (fseek(f, (long)off, SEEK_SET) != 0) {
        return false;
    }
    while (len > 0) {
        size_t n = len < sizeof(buf) ? len : sizeof(buf);

        if (fread(buf, 1, n, f) != n) {
            return false;
        }
        *crc = coop_crc32_update(*crc, buf, n);
        len -= n;
    }
    return true;
}

bool coop_manifest_hash_file(const char* path, uint32_t* size, uint32_t* crc)
{
    FILE* f;
    long end;
    uint64_t sz;
    uint32_t c = 0;
    unsigned int i;
    bool ok = true;

    f = fopen(path, "rb");
    if (f == NULL) {
        return false;
    }
    if (fseek(f, 0, SEEK_END) != 0 || (end = ftell(f)) < 0) {
        fclose(f);
        return false;
    }
    sz = (uint64_t)end;
    c = coop_crc32_update(c, &sz, sizeof(sz));
    if (sz <= 2u * SAMPLE_EDGE + SAMPLE_COUNT * SAMPLE_BLOCK) {
        ok = hash_range(f, 0, (size_t)sz, &c); /* small: the whole file */
    } else {
        ok = hash_range(f, 0, SAMPLE_EDGE, &c) && hash_range(f, sz - SAMPLE_EDGE, SAMPLE_EDGE, &c);
        for (i = 0; ok && i < SAMPLE_COUNT; i++) {
            uint64_t span = sz - 2u * SAMPLE_EDGE - SAMPLE_BLOCK;

            ok = hash_range(f, SAMPLE_EDGE + span * i / (SAMPLE_COUNT - 1), SAMPLE_BLOCK, &c);
        }
    }
    fclose(f);
    if (!ok) {
        return false;
    }
    *size = (uint32_t)(sz & 0xFFFFFFFFu);
    *crc = c;
    return true;
}

static CoopManifest cache;
static char cache_dir[260];
static bool cache_valid;

void coop_manifest_cache_clear(void)
{
    cache_valid = false;
}

static void add_file(CoopManifest* m, const char* shown, const char* path)
{
    CoopManifestFile* f;

    if (m->count >= COOP_MANIFEST_MAX_FILES) {
        return;
    }
    f = &m->files[m->count];
    memset(f, 0, sizeof(*f));
    if (!coop_manifest_hash_file(path, &f->size, &f->crc)) {
        return;
    }
    snprintf(f->name, sizeof(f->name), "%s", shown);
    m->count++;
}

static bool exists(const char* path)
{
    FILE* f = fopen(path, "rb");

    if (f != NULL) {
        fclose(f);
        return true;
    }
    return false;
}

void coop_manifest_build(CoopManifest* m, const char* base_dir, const char* module)
{
    static const char* const rules[] = { "ArcanumA_Rules.dat", "arcanum1.dat", "Arcanum1.dat", "arcanum.dat" };
    static const char* const mdirs[] = { "Modules", "modules" };
    char dir[260];
    char path[600];
    char shown[COOP_MANIFEST_NAME];
    size_t i;
    int p;

    if (base_dir == NULL || base_dir[0] == '\0') {
        base_dir = ".";
    }
    if (module == NULL) {
        module = "";
    }
    if (cache_valid && strcmp(cache_dir, base_dir) == 0 && strcmp(cache.module, module) == 0) {
        *m = cache;
        return;
    }
    memset(m, 0, sizeof(*m));
    snprintf(m->module, sizeof(m->module), "%s", module);
    snprintf(dir, sizeof(dir), "%s", base_dir);

    for (i = 0; i < sizeof(rules) / sizeof(rules[0]); i++) {
        snprintf(path, sizeof(path), "%s/%s", dir, rules[i]);
        if (exists(path)) {
            add_file(m, rules[i], path);
        }
    }
    if (module[0] != '\0') {
        for (i = 0; i < 2; i++) {
            snprintf(path, sizeof(path), "%s/%s/%s.dat", dir, mdirs[i], module);
            if (exists(path)) {
                snprintf(shown, sizeof(shown), "%.30s.dat", module);
                add_file(m, shown, path);
                for (p = 0; p < 10; p++) {
                    snprintf(path, sizeof(path), "%s/%s/%s.patch%d", dir, mdirs[i], module, p);
                    if (exists(path)) {
                        snprintf(shown, sizeof(shown), "%.26s.patch%d", module, p);
                        add_file(m, shown, path);
                    }
                }
                break;
            }
        }
    }
    cache = *m;
    snprintf(cache_dir, sizeof(cache_dir), "%s", base_dir);
    cache_valid = true;
}

static void put32(unsigned char** p, uint32_t v)
{
    (*p)[0] = (unsigned char)v;
    (*p)[1] = (unsigned char)(v >> 8);
    (*p)[2] = (unsigned char)(v >> 16);
    (*p)[3] = (unsigned char)(v >> 24);
    *p += 4;
}

static uint32_t get32(const unsigned char** p)
{
    uint32_t v = (uint32_t)(*p)[0] | ((uint32_t)(*p)[1] << 8) | ((uint32_t)(*p)[2] << 16) | ((uint32_t)(*p)[3] << 24);

    *p += 4;
    return v;
}

size_t coop_manifest_encode(const CoopManifest* m, unsigned char* out, size_t cap)
{
    unsigned char* p = out;
    int i;
    size_t need = COOP_MANIFEST_HEAD + (size_t)m->count * COOP_MANIFEST_ENTRY;

    if (m->count < 0 || m->count > COOP_MANIFEST_MAX_FILES || cap < need) {
        return 0;
    }
    put32(&p, COOP_MANIFEST_MAGIC);
    put32(&p, (uint32_t)m->count);
    memset(p, 0, COOP_MANIFEST_MODULE);
    memcpy(p, m->module, strnlen(m->module, COOP_MANIFEST_MODULE - 1));
    p += COOP_MANIFEST_MODULE;
    for (i = 0; i < m->count; i++) {
        memset(p, 0, COOP_MANIFEST_NAME);
        memcpy(p, m->files[i].name, strnlen(m->files[i].name, COOP_MANIFEST_NAME - 1));
        p += COOP_MANIFEST_NAME;
        put32(&p, m->files[i].size);
        put32(&p, m->files[i].crc);
    }
    return (size_t)(p - out);
}

bool coop_manifest_decode(const unsigned char* data, size_t len, CoopManifest* m)
{
    const unsigned char* p = data;
    uint32_t n;
    uint32_t i;

    memset(m, 0, sizeof(*m));
    if (data == NULL || len < COOP_MANIFEST_HEAD || get32(&p) != COOP_MANIFEST_MAGIC) {
        return false;
    }
    n = get32(&p);
    if (n > COOP_MANIFEST_MAX_FILES || len != COOP_MANIFEST_HEAD + (size_t)n * COOP_MANIFEST_ENTRY) {
        return false;
    }
    memcpy(m->module, p, COOP_MANIFEST_MODULE);
    m->module[COOP_MANIFEST_MODULE - 1] = '\0';
    p += COOP_MANIFEST_MODULE;
    for (i = 0; i < n; i++) {
        memcpy(m->files[i].name, p, COOP_MANIFEST_NAME);
        m->files[i].name[COOP_MANIFEST_NAME - 1] = '\0';
        p += COOP_MANIFEST_NAME;
        m->files[i].size = get32(&p);
        m->files[i].crc = get32(&p);
    }
    m->count = (int)n;
    return true;
}

int coop_manifest_compare(const CoopManifest* host, const CoopManifest* client, CoopManifestDiff* out)
{
    int i;
    int j;

    memset(out, 0, sizeof(*out));
    out->module_differs = strcasecmp(host->module, client->module) != 0;
    for (i = 0; i < host->count; i++) {
        const CoopManifestFile* h = &host->files[i];
        const CoopManifestFile* c = NULL;

        for (j = 0; j < client->count; j++) {
            if (strcasecmp(h->name, client->files[j].name) == 0) {
                c = &client->files[j];
                break;
            }
        }
        if (c == NULL) {
            if (out->n_missing < 4) {
                snprintf(out->missing[out->n_missing], COOP_MANIFEST_NAME, "%s", h->name);
            }
            out->n_missing++;
        } else if (c->size != h->size || c->crc != h->crc) {
            if (out->n_differ < 4) {
                snprintf(out->differ[out->n_differ], COOP_MANIFEST_NAME, "%s", h->name);
            }
            out->n_differ++;
        }
    }
    return (out->module_differs ? 1 : 0) + out->n_differ + out->n_missing;
}

int coop_manifest_verdict(const CoopManifestDiff* d, int mode)
{
    if (mode == COOP_DATACHECK_OFF) {
        return 0;
    }
    if (d->module_differs) {
        return 2;
    }
    if (d->n_differ + d->n_missing == 0) {
        return 0;
    }
    return mode == COOP_DATACHECK_STRICT ? 2 : 1;
}

static void list_names(char* out, size_t cap, char names[][COOP_MANIFEST_NAME], int n)
{
    int i;
    size_t used = strlen(out);

    for (i = 0; i < n && i < 4; i++) {
        used += (size_t)snprintf(out + used, cap > used ? cap - used : 0, "%s%s", i ? ", " : "", names[i]);
    }
    if (n > 4) {
        snprintf(out + used, cap > used ? cap - used : 0, " +%d", n - 4);
    }
}

void coop_manifest_diff_text(const CoopManifestDiff* d, const char* host_module, const char* client_module, bool ru,
    char* out, size_t cap)
{
    if (cap == 0) {
        return;
    }
    out[0] = '\0';
    if (d->module_differs) {
        snprintf(out, cap, ru ? "Модуль не совпадает: у хоста \"%s\", у вас \"%s\". " : "Module mismatch: host \"%s\", you \"%s\". ",
            host_module, client_module);
    }
    if (d->n_differ > 0) {
        size_t used = strlen(out);

        snprintf(out + used, cap - used, "%s", ru ? "Отличаются файлы данных: " : "Different data files: ");
        list_names(out, cap, (char(*)[COOP_MANIFEST_NAME])d->differ, d->n_differ);
        used = strlen(out);
        snprintf(out + used, cap - used, ". ");
    }
    if (d->n_missing > 0) {
        size_t used = strlen(out);

        snprintf(out + used, cap - used, "%s", ru ? "Нет файлов: " : "Missing data files: ");
        list_names(out, cap, (char(*)[COOP_MANIFEST_NAME])d->missing, d->n_missing);
        used = strlen(out);
        snprintf(out + used, cap - used, ". ");
    }
}

int coop_manifest_mode_parse(const char* s, int fallback)
{
    if (s == NULL || s[0] == '\0') {
        return fallback;
    }
    if (strcasecmp(s, "off") == 0 || strcmp(s, "0") == 0) {
        return COOP_DATACHECK_OFF;
    }
    if (strcasecmp(s, "warn") == 0 || strcmp(s, "1") == 0) {
        return COOP_DATACHECK_WARN;
    }
    if (strcasecmp(s, "strict") == 0 || strcmp(s, "2") == 0) {
        return COOP_DATACHECK_STRICT;
    }
    return fallback;
}
