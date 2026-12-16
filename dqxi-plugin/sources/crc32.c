#include <3ds.h>
#include "crc32.h"
#include "fs_util.h"

static u32 s_table[256];
static u8  s_chunk[0x4000];

static void table_init(void)
{
    u32 i, j, c;

    if (s_table[1]) return;
    for (i = 0; i < 256; i++) {
        c = i;
        for (j = 0; j < 8; j++) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        s_table[i] = c;
    }
}

u32 Crc32_Buffer(u32 crc, const void *data, u32 len)
{
    const u8 *p = (const u8 *)data;
    u32 i;

    table_init();
    crc = ~crc;
    for (i = 0; i < len; i++) crc = s_table[(crc ^ p[i]) & 0xFF] ^ (crc >> 8);
    return ~crc;
}

u32 Crc32_File(const char *path)
{
    u64 size = 0;
    u32 crc = 0, got = 0, offset = 0;
    Handle f;

    if (!FsuSize(path, &size) || size == 0) return 0;
    if (!FsuOpenRead(path, &f)) return 0;
    while (offset < size) {
        got = 0;
        if (R_FAILED(FSFILE_Read(f, &got, offset, s_chunk, sizeof(s_chunk))) || got == 0) break;
        crc = Crc32_Buffer(crc, s_chunk, got);
        offset += got;
    }
    FSFILE_Close(f);
    return crc;
}
