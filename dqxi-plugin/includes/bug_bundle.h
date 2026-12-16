#pragma once
#include <3ds/types.h>

// Writes reports/plugin/bug_<stamp>/{log.txt, crash.dmp?} from the current ring buffer and copies
// the newest Luma arm11 crash dump if present. Returns the report dir in outDir.
void Bundle_Make(char *outDir, u32 outSize);

// The breadcrumb log, plugin/log.txt: the ring's new events are APPENDED to it (once a second,
// and before exit/sleep), across sessions, each session opened by a "=== session ... ===" line.
// The application sends it and empties it. At LOG_FILE_MAX (3 MiB) it stops for good: one last
// line says why and nothing more is written until the file is emptied (checked at boot).
void Bundle_LogInit(void);              // reads the current size once; call at boot, after the crash net
void Bundle_FlushLog(void);             // no-op when off, full, or nothing new
void Bundle_SetLogEnabled(bool on);     // the menu toggle
bool Bundle_LogFull(void);

#include "common.h"

// Crash net: call ONCE at boot, BEFORE the first flush. If a Luma arm11 dump newer than the one we
// recorded last session exists, the game crashed: pair the tail of plugin/log.txt (the previous
// session's events, flushed up to the abort -> it names the last pack + message id) with the
// dump by writing plugin/luma_crash_context.txt and copying the dump to plugin/luma_crash.dmp.
// Returns true if a new crash was paired.
bool Bundle_CrashNetOnBoot(void);
