#pragma once
#include <3ds/types.h>

// Optional symbol map written by the installer application from the kit's _CODEBIN_MAP.tsv:
// one line per range, "<hex start VA>\t<hex end VA>\t<label>". Lets the crash report name the
// kit patch that owns an address. Absent file = no symbols, everything still works.

#define SYMBOLS_MAX      256   // engine export = 123 ranges, kit patches merge in
#define SYMBOL_LABEL_MAX 48

typedef struct {
    u32  start;
    u32  end;      // exclusive
    char label[SYMBOL_LABEL_MAX];
} Symbol;

void          Symbols_Load(void);            // plugin thread, at boot
u32           Symbols_Count(void);
const Symbol *Symbols_Find(u32 address);     // handler-safe (no allocation, no libc)
