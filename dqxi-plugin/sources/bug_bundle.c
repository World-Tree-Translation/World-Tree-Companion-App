#include <3ds.h>
#include <string.h>
#include <stdio.h>
#include "bug_bundle.h"
#include "fs_util.h"
#include "log_ring.h"
#include "common.h"
#include "fmt.h"
#include "memreport.h"

static char s_logbuf[LOG_RING_SIZE * (LOG_TEXT_MAX + 40)];

// The breadcrumb log (plugin/log.txt) is appended to, across sessions, until it reaches
// LOG_FILE_MAX; the application sends it and empties it. Since 0.9.0 nothing is appended during
// play: the events stay in the RAM ring (log_ring.h) and are written only with a crash or a
// manual report (bug_bundle.h). Its size is read once at boot, then taken from each append.
#define LOG_FULL_RESERVE  128     // room kept in s_logbuf for the "log full" closing line

static u32  s_flushedSeq;         // next ring event to append
static u64  s_logSize;            // size of log.txt after the last append (or at boot)
static bool s_logEnabled = true;  // the menu toggle
static bool s_logFull;            // reached LOG_FILE_MAX: off until the app empties the file
static bool s_sessionOpened;      // the session line goes in front of the first events

void Bundle_LogInit(void)
{
    u64 size = 0;

    FsuSize(LOG_FILE, &size);
    s_logSize = size;
    s_logFull = (size >= LOG_FILE_MAX);
    if (s_logFull)
        LogPushf(LK_INFO, "breadcrumb log full (%llu bytes): SD logging off", size);
}

void Bundle_SetLogEnabled(bool on)
{
    if (on != s_logEnabled)
        LogPushf(LK_INFO, "breadcrumb log %s from the menu", on ? "on" : "off");
    s_logEnabled = on;
}

bool Bundle_LogFull(void)    { return s_logFull; }

void Bundle_FlushLog(void)
{
    char when[20];
    u32 n = 0;
    int hn;
    bool closing = false;

    if (!s_logEnabled || s_logFull) return;
    if (!s_sessionOpened) {
        FmtTimeHuman(osGetTime(), when);
        hn = snprintf(s_logbuf, sizeof(s_logbuf), "=== session %s, plugin %s ===\n", when, PLUGIN_VERSION);
        if (hn > 0) n = (u32)hn;
    }
    n += LogDumpSince(&s_flushedSeq, s_logbuf + n, sizeof(s_logbuf) - n - LOG_FULL_RESERVE);
    if (n == 0) return;                       // nothing new since the last flush: no SD write
    if (s_logSize + n >= LOG_FILE_MAX) {
        // Last write: the file ends just over the cap, its final line saying why.
        hn = snprintf(s_logbuf + n, sizeof(s_logbuf) - n,
                      "=== breadcrumb log full (3 MB): logging stopped, send it from the app ===\n");
        if (hn > 0) n += (u32)hn;
        closing = true;
    }
    if (R_FAILED(FsuAppend(LOG_FILE, s_logbuf, n, &s_logSize))) {
        LogPush(LK_INFO, "breadcrumb log: SD append failed");
        return;
    }
    s_sessionOpened = true;
    s_logFull = closing;
    if (s_logFull)
        LogPushf(LK_INFO, "breadcrumb log full (%llu bytes): SD logging off", s_logSize);
}

void Bundle_Make(char *outDir, u32 outSize)
{
    u64 ts = osGetTime();

    char dir[64];
    { char stamp[16]; FmtTimeStamp(ts, stamp); snprintf(dir, sizeof(dir), PLUGIN_REPORTS "/bug_%s", stamp); }
        FsuMkdir(dir);

    // log.txt
    int hn = snprintf(s_logbuf, sizeof(s_logbuf),
                      "DQXI bug bundle\nplugin=%s\nts=%llu\n"
                      "--- ring (oldest first) ---\n",
                      PLUGIN_VERSION, ts);
    if (hn < 0) hn = 0;
    u32 n = (u32)hn + LogDump(s_logbuf + hn, sizeof(s_logbuf) - hn);

    char path[96];
    snprintf(path, sizeof(path), "%s/log.txt", dir);
    FsuWrite(path, s_logbuf, n);

    // The memory history and the full walk of h10m (memreport.h): the game is paused (menu).
    {
        MemReport m;
        MemReport_Collect(&m);
        MemReport_WriteFiles(&m, dir, false);
        MemReport_Free(&m);
    }

    // crash.dmp : copy the newest Luma arm11 dump if one exists (correlation by recency).
    char dump[80];
    if (FsuLatestLumaDump(dump, sizeof(dump))) {
        snprintf(path, sizeof(path), "%s/crash.dmp", dir);
        FsuCopy(dump, path);
    }

    if (outDir) { strncpy(outDir, dir, outSize - 1); outDir[outSize - 1] = 0; }
    LogPushf(LK_INFO, "bundle -> %s", dir);
    Bundle_FlushLog();
}

bool Bundle_CrashNetOnBoot(void)
{
    char dump[80];
    bool have = FsuLatestLumaDump(dump, sizeof(dump));   // newest /luma/dumps/arm11/crash_dump_*.dmp
    if (!have) return false;

    // Compare against the dump we recorded last time we booted.
    char marker[80] = {0};
    FsuRead(LAST_DMP_FILE, marker, sizeof(marker) - 1);

    bool isNew = (strcmp(dump, marker) != 0);
    if (isNew) {
        // The tail of log.txt is the last crash or report written, which may predate this dump:
        // since 0.9.0 the breadcrumbs reach the card only with a report (each session line has
        // its time). A crash the handler saw has its own report with the breadcrumbs.
        static char prev[sizeof(s_logbuf)];
        u64 size = 0;
        u64 from = 0;
        u32 pn = 0;
        if (FsuSize(LOG_FILE, &size) && size > 0) {
            from = (size > sizeof(prev) - 1) ? size - (sizeof(prev) - 1) : 0;
            pn = FsuReadAt(LOG_FILE, from, prev, sizeof(prev) - 1);
        }
        prev[pn] = 0;

        int hn = snprintf(s_logbuf, sizeof(s_logbuf),
                          "DQXI CRASH CONTEXT (paired at next boot)\n"
                          "luma_dump=%s\n"
                          "--- tail of the breadcrumb log (last crash or report written, may predate this dump) ---\n%s",
                          dump, prev);
        if (hn < 0) hn = 0;
                FsuWrite(PLUGIN_DIR "/luma_crash_context.txt", s_logbuf, (u32)hn);

        // also copy the dump next to the context for a self-contained report
        FsuCopy(dump, PLUGIN_DIR "/luma_crash.dmp");
    }

    FsuWrite(LAST_DMP_FILE, dump, strlen(dump));
    return isNew;
}
