#pragma once
#include <3ds/types.h>
#include "memscan.h"

// Writes the Azahar tap's session journal, from the console.
//
// Why a second file next to report.json: the kit reads geometry and the build fingerprint ONLY
// from a journal (`dqxikit/tools/captures.py`, see PARITY_CONTRACT.md §2). A report.json alone is
// filed as a legacy capture with no measured sizes and no build attribution. The journal is the
// same format on both sides, so nothing has to change in the kit to accept a console capture.
//
// One dump = one session: a `session` header, one `box` line per text box found, one `screen`
// line for the whole snapshot, and `session_end`. `started_utc` is omitted on purpose, the
// console clock being local with an offset the plugin cannot know.
bool Journal_Write(const char *dir, const char *stamp, u64 whenMs, const MsResult *r, u32 scanMs);
