#include <3ds.h>
#include <stdlib.h>
#include <string.h>
#include "build_fp.h"
#include "common.h"
#include "crc32.h"
#include "fs_util.h"
#include "log_ring.h"
#include "sha256.h"
#include "build_tag.h"

#define ROMFS_PREFIX     "romfs/"
#define ROMFS_PREFIX_LEN 6

typedef struct {
    const char *rel;      // path relative to the romfs root, NUL-terminated inside the JSON buffer
    u32         size;
} FpEntry;

static BuildFingerprint s_fp;
static u8 s_chunk[0x4000];

// Decimal into a small buffer; returns the length. No snprintf: this runs at boot, keep it cheap.
static u32 dec_of(u32 v, char *out)
{
    char tmp[12];
    u32 n = 0, i = 0;

    if (v == 0) { out[0] = '0'; out[1] = 0; return 1; }
    while (v) { tmp[n++] = (char)('0' + (v % 10)); v /= 10; }
    while (n) out[i++] = tmp[--n];
    out[i] = 0;
    return i;
}

static int cmp_entry(const void *x, const void *y)
{
    // strcmp order == Python's byte order on these ASCII paths: NUL sorts before any character,
    // so a shorter path that is a prefix of another comes first, exactly as the kit sorts.
    return strcmp(((const FpEntry *)x)->rel, ((const FpEntry *)y)->rel);
}

static void hash_code_ips(void)
{
    u64 size = 0;
    u32 got = 0, offset = 0;
    Sha256 c;
    Handle f;

    if (!FsuSize(CODE_IPS_FILE, &size) || size == 0) return;
    if (!FsuOpenRead(CODE_IPS_FILE, &f)) return;
    Sha256_Init(&c);
    while (offset < size) {
        got = 0;
        if (R_FAILED(FSFILE_Read(f, &got, offset, s_chunk, sizeof(s_chunk))) || got == 0) break;
        Sha256_Update(&c, s_chunk, got);
        offset += got;
    }
    FSFILE_Close(f);
    if (offset == 0) return;
    Sha256_FinalHex(&c, s_fp.codeSha);
    s_fp.codeSize = offset;
    s_fp.codeCrc = Crc32_File(CODE_IPS_FILE);
    s_fp.codeOk = true;
}

// One manifest entry: `"path": "romfs/...",` then `"size": N` (the installer writes the keys in
// alphabetical order, so size always follows path inside the same object).
static char *entry_at(char *p, FpEntry *out)
{
    char *q = strstr(p, "\"path\"");
    u32 v = 0;

    if (!q) return 0;
    q += 6;
    while (*q && *q != '"') q++;                  // opening quote of the value
    if (!*q) return 0;
    out->rel = ++q;
    while (*q && *q != '"') q++;
    if (!*q) return 0;
    *q++ = 0;                                     // terminate the path in place
    q = strstr(q, "\"size\"");
    if (!q) return 0;
    q += 6;
    while (*q == ' ' || *q == ':') q++;
    while (*q >= '0' && *q <= '9') { v = v * 10 + (u32)(*q - '0'); q++; }
    out->size = v;
    return q;
}

static void hash_manifest(void)
{
    u64 size = 0;
    u32 count = 0, used = 0, i, n;
    char *json = 0;
    char *p;
    FpEntry *list = 0;
    FpEntry one;
    Sha256 c;
    char num[12];

    if (!FsuSize(INSTALLED_FILE, &size) || size == 0 || size > 4u * 1024u * 1024u) return;
    json = (char *)malloc((u32)size + 1);
    if (!json) return;
    n = FsuRead(INSTALLED_FILE, json, (u32)size);
    json[n] = 0;
    s_fp.present = n > 0;
    p = strstr(json, "\"build\"");
    if (p) {
        p += 7;
        while (*p == ' ' || *p == ':') p++;
        while (*p >= '0' && *p <= '9') { s_fp.build = s_fp.build * 10u + (u32)(*p - '0'); p++; }
    }
    for (p = json; (p = strstr(p, "\"path\"")) != 0; p += 6) count++;
    if (count == 0) { free(json); return; }
    list = (FpEntry *)malloc(sizeof(FpEntry) * count);
    if (!list) { free(json); return; }
    p = json;
    while (used < count && (p = entry_at(p, &one)) != 0) {
        if (strncmp(one.rel, ROMFS_PREFIX, ROMFS_PREFIX_LEN) != 0) continue;
        one.rel += ROMFS_PREFIX_LEN;
        list[used++] = one;
    }
    if (used == 0) { free(list); free(json); return; }
    qsort(list, used, sizeof(FpEntry), cmp_entry);
    Sha256_Init(&c);
    for (i = 0; i < used; i++) {
        Sha256_Update(&c, list[i].rel, (u32)strlen(list[i].rel));
        Sha256_Update(&c, "\t", 1);
        Sha256_Update(&c, num, dec_of(list[i].size, num));
        Sha256_Update(&c, "\n", 1);
        s_fp.bytes += list[i].size;
    }
    Sha256_FinalHex(&c, s_fp.listSha);
    s_fp.files = used;
    s_fp.romfsOk = true;
    free(list);
    free(json);
}

// The build tag the kit wrote into code.bin (LayerPatches package or CIA patch) carries the same
// fingerprint, computed by the kit from the build: it identifies what is RUNNING, whatever installed it.
static bool from_tag(void)
{
    const BuildTag *t = BuildTag_Get();

    if (t->state != BUILD_TAG_OK) return false;
    s_fp.present = true;
    s_fp.fromTag = true;
    s_fp.build = t->build;
    s_fp.codeOk = true;
    s_fp.codeSize = t->codeSize;
    s_fp.codeCrc = 0;                              // not in the tag
    memcpy(s_fp.codeSha, t->codeSha, sizeof(s_fp.codeSha));
    s_fp.romfsOk = true;
    s_fp.files = t->romfsFiles;
    s_fp.bytes = t->romfsBytes;
    memcpy(s_fp.listSha, t->listSha, sizeof(s_fp.listSha));
    return true;
}

void BuildFp_Compute(void)
{
    memset(&s_fp, 0, sizeof(s_fp));
    if (from_tag()) {
        LogPushf(LK_INFO, "build fp: from build tag, %s, %lu files", BuildTag_Get()->label, s_fp.files);
        return;
    }
    hash_code_ips();
    hash_manifest();
    if (s_fp.romfsOk)
        LogPushf(LK_INFO, "build fp: b%lu, %lu files, code.ips %lu B crc %08lX",
                 s_fp.build, s_fp.files, s_fp.codeSize, s_fp.codeCrc);
    else
        LogPush(LK_INFO, "build fp: unavailable (no build tag, no installed.json manifest)");
}

const BuildFingerprint *BuildFp_Get(void)
{
    return &s_fp;
}
