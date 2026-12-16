// Host driver for build_tag.c: one hex-encoded 104-byte slot per stdin line, one result per line:
//   ABSENT | INVALID | OK <lang> <build> <variant> <test> <files> <bytes> <codesize> <listsha> <codesha>  <label>
#include <stdio.h>
#include <string.h>
#include "build_tag.h"
#include "crc32.h"

u32 Crc32_Buffer(u32 crc, const void *data, u32 len)      // same as sources/crc32.c
{
    const u8 *p = (const u8 *)data;
    u32 i, j;
    crc = ~crc;
    for (i = 0; i < len; i++) {
        crc ^= p[i];
        for (j = 0; j < 8; j++) crc = (crc & 1) ? (0xEDB88320u ^ (crc >> 1)) : (crc >> 1);
    }
    return ~crc;
}

int main(void)
{
    char line[512];
    u8 raw[BUILD_TAG_LEN];
    BuildTag t;
    u32 i, v;

    while (fgets(line, sizeof(line), stdin)) {
        if (strlen(line) < 2 * BUILD_TAG_LEN) { puts("BADLINE"); continue; }
        for (i = 0; i < BUILD_TAG_LEN; i++) { sscanf(line + 2 * i, "%2x", &v); raw[i] = (u8)v; }
        switch (BuildTag_Parse(raw, &t)) {
        case BUILD_TAG_ABSENT: puts("ABSENT"); break;
        case BUILD_TAG_INVALID: puts("INVALID"); break;
        default:
            printf("OK %s %u %s %d %u %u %u %s %s %s\n", t.lang, (unsigned)t.build,
                   BuildTag_VariantName(t.variant), t.test ? 1 : 0, (unsigned)t.romfsFiles,
                   (unsigned)t.romfsBytes, (unsigned)t.codeSize, t.listSha, t.codeSha, t.label);
        }
    }
    return 0;
}
