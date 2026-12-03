#ifndef ARCANUM_COOP_MANIFEST_H_
#define ARCANUM_COOP_MANIFEST_H_

/* Coop Middle M10: join handshake data check.
 *
 * The client sends its module name and a small manifest (size + CRC-32 of the
 * gameplay data files: the rules .dat in the game folder and the module .dat
 * with its .patchN files) inside HELLO. The host compares it with its own.
 * Only game DATA is hashed (never the exe, ini, cfg or loose patch files), so
 * HighRes / MVT / UAP exe installs match a plain Steam copy. Language, art
 * and sound .dat files are not part of the manifest (they differ by edition
 * and do not affect the simulation). Big files are hashed by sampling
 * (first and last 1 MB + 32 spread 64 KB blocks + the size), cached per
 * process. Pure functions: no engine state. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define COOP_MANIFEST_MAX_FILES 20
#define COOP_MANIFEST_NAME 40
#define COOP_MANIFEST_MODULE 32
#define COOP_MANIFEST_MAGIC 0x314D4F43u /* "COM1" */
#define COOP_MANIFEST_HEAD 40 /* magic u32, count u32, module[32] */
#define COOP_MANIFEST_ENTRY 48 /* name[40], size u32, crc u32 */
#define COOP_MANIFEST_MAX_WIRE (COOP_MANIFEST_HEAD + COOP_MANIFEST_MAX_FILES * COOP_MANIFEST_ENTRY)

/* ini [Coop] DataCheck / env ARCANUM_COOP_DATACHECK: how the host reacts. */
#define COOP_DATACHECK_OFF 0 /* nothing is compared */
#define COOP_DATACHECK_WARN 1 /* default: module name refuses, .dat hash only warns */
#define COOP_DATACHECK_STRICT 2 /* module name and any gameplay .dat mismatch refuse */

typedef struct CoopManifestFile {
    char name[COOP_MANIFEST_NAME];
    uint32_t size;
    uint32_t crc;
} CoopManifestFile;

typedef struct CoopManifest {
    char module[COOP_MANIFEST_MODULE];
    int count;
    CoopManifestFile files[COOP_MANIFEST_MAX_FILES];
} CoopManifest;

typedef struct CoopManifestDiff {
    bool module_differs;
    int n_differ; /* same name, other size / crc */
    int n_missing; /* host has it, the client does not */
    char differ[4][COOP_MANIFEST_NAME]; /* first few names, for the message */
    char missing[4][COOP_MANIFEST_NAME];
} CoopManifestDiff;

uint32_t coop_crc32_update(uint32_t crc, const void* data, size_t len);
/* Sampled hash of one file; false when it cannot be read. */
bool coop_manifest_hash_file(const char* path, uint32_t* size, uint32_t* crc);
/* Scans base_dir ("" or "." = the game folder) for the rules .dat and
   <Modules|modules>/<module>.dat(+.patch0..9). Cached after the first call
   for the same (dir, module); coop_manifest_cache_clear() drops it. */
void coop_manifest_build(CoopManifest* m, const char* base_dir, const char* module);
void coop_manifest_cache_clear(void);

size_t coop_manifest_encode(const CoopManifest* m, unsigned char* out, size_t cap);
bool coop_manifest_decode(const unsigned char* data, size_t len, CoopManifest* m);

/* host = ours, client = theirs. Returns the number of problems. Files only
   the client has are ignored (extra data does not hurt). */
int coop_manifest_compare(const CoopManifest* host, const CoopManifest* client, CoopManifestDiff* out);
/* Decision for a handshake: 0 = accept, 1 = accept with warning, 2 = refuse. */
int coop_manifest_verdict(const CoopManifestDiff* d, int mode);
/* Human text (EN, or RU when ru) listing what differs. */
void coop_manifest_diff_text(const CoopManifestDiff* d, const char* host_module, const char* client_module, bool ru,
    char* out, size_t cap);

int coop_manifest_mode_parse(const char* s, int fallback);

#endif
