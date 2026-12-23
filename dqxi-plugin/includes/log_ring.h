#pragma once
#include <3ds/types.h>
#include "fmt.h"

// Ring buffer of the last bug-relevant events (file open / message id / verbatim text /
// "crash imminent" markers). Flushed FREQUENTLY to SD so it survives a crash: at the data
// abort the plugin thread dies too, so we never rely on a flush AT the exact moment.

#define LOG_RING_SIZE   (64)
#define LOG_TEXT_MAX     (110)

// event kinds — single char, easy to grep in log.txt
#define LK_CRASH    'X'   // CRASH IMMINENT detected just before a known faulting function
#define LK_INFO     'I'   // plugin lifecycle (boot, bundle written, hook on/off)

typedef struct {
    u64  ts;                     // osGetTime() ms — correlates with luma .dmp file time
    char kind;
    char text[LOG_TEXT_MAX];
} LogEvent;

void LogInit(void);
// thread-safe-ish push (single producer game thread + our thread; guarded by a light lock)
void LogPush(char kind, const char *text);
void LogPushf(char kind, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

// Serialize the whole ring (oldest -> newest) into a caller buffer as text. Returns length.
u32  LogDump(char *out, u32 outSize);

// Only the events pushed since `*seq` (a sequence number, 0 at boot), oldest first, for the
// appending breadcrumb log; advances `*seq` past what was written. Events the ring dropped
// before they could be written are announced by one "... N event(s) lost ..." line.
u32  LogDumpSince(u32 *seq, char *out, u32 outSize);

// Same content without lock or libc, into a Fmt builder (crash handler).
void LogFormatRaw(Fmt *f);

