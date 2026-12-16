#include <3ds.h>
#include "utf16.h"
#include "memscan.h"

static const char HEXD[] = "0123456789ABCDEF";

u32 Utf16_Decode(u32 ptr, u32 maxUnits, char *out, u32 outSize)
{
    u32 i, n = 0, k;
    u16 u = 0, id = 0;
    int mode = 0;
    char tok[12];
    const char *t;
    if (outSize == 0) return 0;
    for (i = 0; i < maxUnits && ptr; ++i) {
        if (!MemScan_Read16(ptr + i * 2, &u) || u == 0) break;
        t = 0;
        if (u == 0x01) { mode = 1; continue; }
        if (u == 0x02) { mode = 2; continue; }
        if (u == 0x03) { mode = 0; continue; }
        if (mode == 2) continue;
        if (u == 0x04) {
            if (!MemScan_Read16(ptr + (i + 1) * 2, &id) || id == 0) break;
            tok[0] = '{'; tok[1] = 'V'; tok[2] = 'A'; tok[3] = 'R'; tok[4] = ':';
            tok[5] = HEXD[(id >> 4) & 0xF]; tok[6] = HEXD[id & 0xF]; tok[7] = '}'; tok[8] = 0;
            t = tok; ++i;
        } else if (u == 0x0A || u == 0x0D) {
            t = "<BR>";
        } else if (u < 0x20) {
            tok[0] = '<'; tok[1] = '0'; tok[2] = 'x';
            tok[3] = HEXD[(u >> 4) & 0xF]; tok[4] = HEXD[u & 0xF]; tok[5] = '>'; tok[6] = 0;
            t = tok;
        }
        if (t) {
            for (k = 0; t[k]; ++k) { if (n + 1 >= outSize) goto done; out[n++] = t[k]; }
        } else if (u < 0x80) {
            if (n + 1 >= outSize) break;
            out[n++] = (char)u;
        } else if (u < 0x800) {
            if (n + 2 >= outSize) break;
            out[n++] = (char)(0xC0 | (u >> 6)); out[n++] = (char)(0x80 | (u & 0x3F));
        } else {
            if (n + 3 >= outSize) break;
            out[n++] = (char)(0xE0 | (u >> 12)); out[n++] = (char)(0x80 | ((u >> 6) & 0x3F));
            out[n++] = (char)(0x80 | (u & 0x3F));
        }
    }
done:
    out[n] = 0;
    return n;
}
