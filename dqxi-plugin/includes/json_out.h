#pragma once
#include <3ds/types.h>
#include "textbuf.h"

// JSON escaping shared by the two writers that must produce the Azahar tap's bytes: report.json
// (window_dump) and the session journal (session_journal).

// Escapes a quote or a backslash; used for names (pane, layout) that are plain ASCII.
void Json_Name(TextBuf *o, const char *s);

// The tap's JsonEscape(Sanitize(text)): control bytes become spaces, then quote and backslash are
// escaped. UTF-8 is passed through, as the tap does.
void Json_Text(TextBuf *o, const char *t);

// The tap's key for a text: FNV-1a 32 over the sanitised UTF-8 bytes.
u32 Json_Fnv1a(const char *t);

// One row of report.json's "memory" array: 20 dwords covering addr-0x10 .. addr+0x3C, the record
// the tap writes. Skips an implausible address; *first tracks the comma.
void Json_MemRow(TextBuf *o, const char *label, u32 addr, bool *first);
