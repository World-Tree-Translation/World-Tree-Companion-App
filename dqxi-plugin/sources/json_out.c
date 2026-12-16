#include <3ds.h>
#include "json_out.h"
#include "memscan.h"

void Json_Name(TextBuf *o, const char *s)
{
    for (; *s; ++s) {
        if (*s == '"' || *s == '\\') TextBuf_Printf(o, "\\%c", *s);
        else TextBuf_Printf(o, "%c", *s);
    }
}

void Json_Text(TextBuf *o, const char *t)
{
    unsigned char c;

    for (; *t; ++t) {
        c = (unsigned char)*t;
        if (c < 0x20) TextBuf_Printf(o, " ");
        else if (c == '"' || c == '\\') TextBuf_Printf(o, "\\%c", c);
        else TextBuf_Printf(o, "%c", c);
    }
}

u32 Json_Fnv1a(const char *t)
{
    u32 h = 2166136261u;

    for (; *t; ++t) {
        h ^= (unsigned char)*t;
        h *= 16777619u;
    }
    return h;
}

void Json_MemRow(TextBuf *o, const char *label, u32 addr, bool *first)
{
    u32 off, a, v;

    if (!MemScan_Plausible(addr)) return;
    if (!*first) TextBuf_Printf(o, ",\n");
    *first = false;
    TextBuf_Printf(o, "    {\"label\": \"%s\", \"addr\": \"0x%08lX\", \"dwords\": [", label, addr);
    for (off = 0; off < 0x50; off += 4) {
        a = addr - 0x10 + off;
        v = 0;
        MemScan_Read32(a, &v);
        TextBuf_Printf(o, "%s\"0x%08lX\"", off ? ", " : "", v);
    }
    TextBuf_Printf(o, "]}");
}
