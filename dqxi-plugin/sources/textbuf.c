#include <3ds.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include "textbuf.h"

static void TextBuf_Free(TextBuf *t);
#include "fs_util.h"

bool TextBuf_Open(TextBuf *t, u32 cap)
{
    t->buf = (char *)malloc(cap);
    t->len = 0;
    t->cap = cap;
    if (t->buf) t->buf[0] = 0;
    return t->buf != 0;
}

void TextBuf_Printf(TextBuf *t, const char *fmt, ...)
{
    va_list ap;
    int n;
    char *nb;

    if (!t->buf) return;
    va_start(ap, fmt);
    n = vsnprintf(t->buf + t->len, t->cap - t->len, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (t->len + (u32)n >= t->cap) {
        nb = (char *)realloc(t->buf, t->cap * 2 + (u32)n + 1);
        if (!nb) return;
        t->buf = nb;
        t->cap = t->cap * 2 + (u32)n + 1;
        va_start(ap, fmt);
        vsnprintf(t->buf + t->len, t->cap - t->len, fmt, ap);
        va_end(ap);
    }
    t->len += (u32)n;
}

void TextBuf_WriteTo(TextBuf *t, const char *dir, const char *name)
{
    char path[160];

    snprintf(path, sizeof(path), "%s/%s", dir, name);
    if (t->buf) FsuWrite(path, t->buf, t->len);
    TextBuf_Free(t);
}

static void TextBuf_Free(TextBuf *t)
{
    free(t->buf);
    t->buf = 0;
    t->len = 0;
    t->cap = 0;
}
