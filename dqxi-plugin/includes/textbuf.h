#pragma once
#include <3ds/types.h>

// Growable text buffer shared by the dump writers (window_dump, session_journal).
//
// Plugin thread only: it allocates and it formats with vsnprintf. The crash handler must never
// touch it — there, buffers are static and formatting is done by hand (see crash_handler.c).
typedef struct { char *buf; u32 len, cap; } TextBuf;

// False when the first allocation failed; every other call is then a no-op.
bool TextBuf_Open(TextBuf *t, u32 cap);

// Appends; grows the buffer when needed. Silently keeps what it has if the growth fails, so a
// dump is never lost entirely because of one long line.
void TextBuf_Printf(TextBuf *t, const char *fmt, ...);

// Writes <dir>/<name>, then releases the buffer.
void TextBuf_WriteTo(TextBuf *t, const char *dir, const char *name);

