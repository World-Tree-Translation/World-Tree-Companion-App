#include <3ds.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>
#include "log_ring.h"
#include "fmt.h"

static LogEvent  s_ring[LOG_RING_SIZE];
static u32       s_head;     // index of next write
static u32       s_count;    // number of valid entries (<= LOG_RING_SIZE)
static u32       s_total;    // events pushed since boot: the sequence number of the next one
static vu32      s_lock;     // cheap spinlock: the crash handler pushes from the faulting thread

static void lock(void)   { while (__atomic_test_and_set(&s_lock, __ATOMIC_ACQUIRE)) svcSleepThread(1000); }
static void unlock(void) { __atomic_clear(&s_lock, __ATOMIC_RELEASE); }

void LogInit(void)
{
    memset(s_ring, 0, sizeof(s_ring));
    s_head = 0;
    s_count = 0;
    s_total = 0;
    s_lock = 0;
}

void LogPush(char kind, const char *text)
{
    lock();
    LogEvent *e = &s_ring[s_head];
    e->ts = osGetTime();
    e->kind = kind;
    strncpy(e->text, text ? text : "", LOG_TEXT_MAX - 1);
    e->text[LOG_TEXT_MAX - 1] = 0;
    s_head = (s_head + 1) % LOG_RING_SIZE;
    if (s_count < LOG_RING_SIZE) ++s_count;
    ++s_total;
    unlock();
}

void LogPushf(char kind, const char *fmt, ...)
{
    char buf[LOG_TEXT_MAX];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    LogPush(kind, buf);
}

u32 LogDump(char *out, u32 outSize)
{
    u32 n = 0;
    lock();
    u32 start = (s_count < LOG_RING_SIZE) ? 0 : s_head;   // oldest
    for (u32 i = 0; i < s_count; ++i) {
        LogEvent *e = &s_ring[(start + i) % LOG_RING_SIZE];
        int w = snprintf(out + n, (n < outSize) ? (outSize - n) : 0,
                         "%llu | %c | %s\n", e->ts, e->kind, e->text);
        if (w < 0) break;
        n += (u32)w;
        if (n >= outSize) { n = outSize; break; }
    }
    unlock();
    return n;
}

u32 LogDumpSince(u32 *seq, char *out, u32 outSize)
{
    u32 n = 0;
    u32 oldest;
    u32 next;
    int w;
    lock();
    oldest = s_total - s_count;                 // sequence number of the oldest event kept
    next = *seq;
    if (next < oldest) {
        // More events than the ring holds since the last flush: say so instead of a silent gap.
        w = snprintf(out, outSize, "... %lu event(s) lost (ring full) ...\n", oldest - next);
        if (w > 0) n = ((u32)w < outSize) ? (u32)w : outSize;
        next = oldest;
    }
    while (next < s_total && n < outSize) {
        LogEvent *e = &s_ring[next % LOG_RING_SIZE];
        w = snprintf(out + n, outSize - n, "%llu | %c | %s\n", e->ts, e->kind, e->text);
        if (w < 0 || (u32)w >= outSize - n) break;   // keep it for the next flush, never half a line
        n += (u32)w;
        next++;
    }
    *seq = next;
    unlock();
    return n;
}

// Handler-safe dump: no lock, no snprintf. Used by the crash report on the faulting thread.
void LogFormatRaw(Fmt *f)
{
    u32 start = (s_count < LOG_RING_SIZE) ? 0 : s_head;
    u32 i;
    for (i = 0; i < s_count; i++) {
        LogEvent *e = &s_ring[(start + i) % LOG_RING_SIZE];
        FmtDec(f, (u32)(e->ts / 1000)); FmtStr(f, " | "); FmtChar(f, e->kind); FmtStr(f, " | ");
        FmtStr(f, e->text); FmtLine(f);
    }
}
