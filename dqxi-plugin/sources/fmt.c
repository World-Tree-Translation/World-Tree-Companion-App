#include <3ds.h>
#include "fmt.h"

static const char HEX[] = "0123456789ABCDEF";

void FmtInit(Fmt *f, char *buf, u32 cap)
{
    f->buf = buf;
    f->cap = cap;
    f->len = 0;
    if (cap) buf[0] = 0;
}

void FmtChar(Fmt *f, char c)
{
    if (f->len + 1 >= f->cap) return;   // keep room for the NUL
    f->buf[f->len++] = c;
    f->buf[f->len] = 0;
}

void FmtStr(Fmt *f, const char *s)
{
    if (!s) return;
    while (*s) FmtChar(f, *s++);
}

void FmtHex32(Fmt *f, u32 v)
{
    int shift;
    for (shift = 28; shift >= 0; shift -= 4) FmtChar(f, HEX[(v >> shift) & 0xF]);
}


void FmtDec(Fmt *f, u32 v)
{
    char tmp[11];
    int n = 0;
    if (v == 0) { FmtChar(f, '0'); return; }
    while (v && n < 10) { tmp[n++] = (char)('0' + v % 10); v /= 10; }
    while (n) FmtChar(f, tmp[--n]);
}

void FmtKeyHex(Fmt *f, const char *key, u32 v)
{
    FmtStr(f, key);
    FmtChar(f, '=');
    FmtHex32(f, v);
    FmtChar(f, ' ');
}

void FmtLine(Fmt *f)
{
    FmtChar(f, '\n');
}

// Days since 1970-01-01 -> civil date (Howard Hinnant's algorithm, public domain).
static void civil_from_days(s32 z, u32 *y, u32 *m, u32 *d)
{
    s32 era, doe, yoe, doy, mp;
    z += 719468;
    era = (z >= 0 ? z : z - 146096) / 146097;
    doe = z - era * 146097;
    yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    mp  = (5 * doy + 2) / 153;
    *d  = (u32)(doy - (153 * mp + 2) / 5 + 1);
    *m  = (u32)(mp < 10 ? mp + 3 : mp - 9);
    *y  = (u32)(yoe + era * 400 + (*m <= 2 ? 1 : 0));
}

static void two(char *out, u32 v) { out[0] = (char)('0' + (v / 10) % 10); out[1] = (char)('0' + v % 10); }

static void split_time(u64 ms, u32 *y, u32 *mo, u32 *d, u32 *h, u32 *mi, u32 *s)
{
    // osGetTime counts from 1900-01-01; 1970-01-01 is 25567 days later.
    u64 secs = ms / 1000;
    s32 days = (s32)(secs / 86400) - 25567;
    u32 rem  = (u32)(secs % 86400);
    civil_from_days(days, y, mo, d);
    *h  = rem / 3600;
    *mi = (rem / 60) % 60;
    *s  = rem % 60;
}

void FmtTimeStamp(u64 ms, char out[16])
{
    u32 y, mo, d, h, mi, s;
    split_time(ms, &y, &mo, &d, &h, &mi, &s);
    two(out, y / 100); two(out + 2, y % 100); two(out + 4, mo); two(out + 6, d);
    out[8] = '_';
    two(out + 9, h); two(out + 11, mi); two(out + 13, s);
    out[15] = 0;
}

void FmtTimeHuman(u64 ms, char out[20])
{
    u32 y, mo, d, h, mi, s;
    split_time(ms, &y, &mo, &d, &h, &mi, &s);
    two(out, y / 100); two(out + 2, y % 100); out[4] = '-'; two(out + 5, mo); out[7] = '-'; two(out + 8, d);
    out[10] = ' ';
    two(out + 11, h); out[13] = ':'; two(out + 14, mi); out[16] = ':'; two(out + 17, s);
    out[19] = 0;
}
