#include <3ds.h>
#include "symbols.h"
#include "fs_util.h"
#include "common.h"

static Symbol s_table[SYMBOLS_MAX];
static u32    s_count;
static char   s_text[16384];   // dqxi-notes/re/symbols.tsv is 4630 bytes on its own

static u32 parse_hex(const char *s, const char **end)
{
    u32 v = 0;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s += 2;
    while (1) {
        char c = *s;
        u32 d;
        if (c >= '0' && c <= '9') d = (u32)(c - '0');
        else if (c >= 'a' && c <= 'f') d = (u32)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') d = (u32)(c - 'A' + 10);
        else break;
        v = (v << 4) | d;
        s++;
    }
    *end = s;
    return v;
}

void Symbols_Load(void)
{
    u32 n = FsuRead(SYMBOLS_FILE, s_text, sizeof(s_text) - 1);
    const char *p = s_text;
    const char *lineEnd;
    const char *q;
    u32 i;

    s_count = 0;
    s_text[n] = 0;
    while (*p && s_count < SYMBOLS_MAX) {
        lineEnd = p;
        while (*lineEnd && *lineEnd != '\n') lineEnd++;
        if (*p != '#' && *p != '\n') {
            Symbol *sym = &s_table[s_count];
            sym->start = parse_hex(p, &q);
            if (*q == '\t' || *q == ' ') {
                q++;
                sym->end = parse_hex(q, &q);
                if (*q == '\t' || *q == ' ') q++;
                i = 0;
                while (q < lineEnd && *q != '\r' && i < SYMBOL_LABEL_MAX - 1) sym->label[i++] = *q++;
                sym->label[i] = 0;
                if (sym->end > sym->start) s_count++;
            }
        }
        p = (*lineEnd == '\n') ? lineEnd + 1 : lineEnd;
    }
}

u32 Symbols_Count(void)
{
    return s_count;
}

const Symbol *Symbols_Find(u32 address)
{
    u32 i;
    for (i = 0; i < s_count; i++) {
        if (address >= s_table[i].start && address < s_table[i].end) return &s_table[i];
    }
    return 0;
}
