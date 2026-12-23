#pragma once
#include <3ds/types.h>

// Tiny text builder with NO newlib dependency. The crash handler runs on the faulting game
// thread, whose TLS holds the game's runtime data, not libctru's: printf/snprintf would read a
// garbage reent pointer there. Everything below only touches the caller's buffer.

typedef struct {
    char *buf;
    u32   cap;
    u32   len;
} Fmt;

void FmtInit(Fmt *f, char *buf, u32 cap);
void FmtStr(Fmt *f, const char *s);
void FmtChar(Fmt *f, char c);
void FmtHex32(Fmt *f, u32 v);            // 8 upper-case hex digits, no prefix
void FmtDec(Fmt *f, u32 v);
void FmtKeyHex(Fmt *f, const char *key, u32 v);   // "key=XXXXXXXX "
void FmtLine(Fmt *f);                    // '\n'

// "AAAAMMJJ_HHMMSS" (15 chars + NUL) from osGetTime() milliseconds (since 1900-01-01).
void FmtTimeStamp(u64 ms, char out[16]);
// "AAAA-MM-JJ HH:MM:SS" (19 chars + NUL).
void FmtTimeHuman(u64 ms, char out[20]);
