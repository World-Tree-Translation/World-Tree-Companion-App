#include <3ds.h>
#include <stdlib.h>
#include <string.h>
#include "png_write.h"

#define STORED_BLOCK_MAX 65535u

static u32 s_crcTable[256];

static void crc_init(void)
{
    u32 i, j, c;
    if (s_crcTable[1]) return;
    for (i = 0; i < 256; i++) {
        c = i;
        for (j = 0; j < 8; j++) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        s_crcTable[i] = c;
    }
}

static u32 crc_of(const u8 *p, u32 n)
{
    u32 crc = 0xFFFFFFFFu;
    u32 i;
    for (i = 0; i < n; i++) crc = s_crcTable[(crc ^ p[i]) & 0xFF] ^ (crc >> 8);
    return ~crc;
}

static void put32be(u8 *p, u32 v)
{
    p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v;
}

// chunk = length(4) type(4) data(n) crc(4); the CRC covers type + data.
static u8 *put_chunk_header(u8 *p, const char *type, u32 length)
{
    put32be(p, length);
    memcpy(p + 4, type, 4);
    return p + 8;
}

static u8 *put_chunk_crc(u8 *chunkType, u8 *end)
{
    put32be(end, crc_of(chunkType, (u32)(end - chunkType)));
    return end + 4;
}

bool Png_EncodeRgb(const u8 *rgb, u32 width, u32 height, u8 **out, u32 *outSize)
{
    u32 rowBytes = width * 3 + 1;                       // filter byte + pixels
    u32 rawSize = rowBytes * height;
    u32 blocks = (rawSize + STORED_BLOCK_MAX - 1) / STORED_BLOCK_MAX;
    u32 zlibSize = 2 + rawSize + blocks * 5 + 4;
    u32 fileSize = 8 + (12 + 13) + (12 + zlibSize) + 12;
    u8 *file;
    u8 *p;
    u8 *type;
    u32 remaining;
    u32 rawPos = 0;
    u32 a = 1, b = 0;                                   // adler32
    u32 y, n, i, len;
    u8 byte;

    *out = 0;
    *outSize = 0;
    file = (u8 *)malloc(fileSize);
    if (!file) return false;
    crc_init();

    p = file;
    memcpy(p, "\x89PNG\r\n\x1a\n", 8); p += 8;

    type = p + 4;
    p = put_chunk_header(p, "IHDR", 13);
    put32be(p, width); put32be(p + 4, height);
    p[8] = 8; p[9] = 2; p[10] = 0; p[11] = 0; p[12] = 0;   // 8-bit, RGB, deflate, no filter, no interlace
    p = put_chunk_crc(type, p + 13);

    type = p + 4;
    p = put_chunk_header(p, "IDAT", zlibSize);
    *p++ = 0x78; *p++ = 0x01;                           // zlib header, no compression
    remaining = rawSize;
    for (n = 0; n < blocks; n++) {
        len = remaining > STORED_BLOCK_MAX ? STORED_BLOCK_MAX : remaining;
        *p++ = (n + 1 == blocks) ? 1 : 0;
        *p++ = (u8)len; *p++ = (u8)(len >> 8);
        *p++ = (u8)~len; *p++ = (u8)(~len >> 8);
        for (i = 0; i < len; i++, rawPos++) {
            y = rawPos / rowBytes;
            byte = (rawPos % rowBytes == 0) ? 0 : rgb[y * width * 3 + (rawPos % rowBytes) - 1];
            *p++ = byte;
            a = (a + byte) % 65521u;
            b = (b + a) % 65521u;
        }
        remaining -= len;
    }
    put32be(p, (b << 16) | a); p += 4;
    p = put_chunk_crc(type, p);

    type = p + 4;
    p = put_chunk_header(p, "IEND", 0);
    p = put_chunk_crc(type, p);

    *out = file;
    *outSize = (u32)(p - file);
    return true;
}
