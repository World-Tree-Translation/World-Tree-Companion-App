#pragma once
#include <3ds/types.h>
#include "crash_handler.h"
#include "textbuf.h"

// The crash-only parts of report.json, so a console crash carries what an Azahar crash bundle
// carries (PARITY_CONTRACT.md §4). Written by the plugin thread from the snapshot the handler
// left behind; the game's memory is still mapped, so every read is real.

// "crash", "fault_kind", "zone_pc", "zone_far", "symbol_pc", "symbol_far", "summary".
void ReportCrash_Keys(TextBuf *o, const CrashSnapshot *c);

// "code" (16 words ending at PC) and "stack" (64 words from SP), each {"from", "words"}.
void ReportCrash_CodeStack(TextBuf *o, const CrashSnapshot *c);

// Memory windows around sp, lr and every register that looks like a pointer, plus the delegate
// and vtable hop the tap follows. Appends to the "memory" array; *first tracks the comma.
void ReportCrash_Regions(TextBuf *o, const CrashSnapshot *c, bool *first);
