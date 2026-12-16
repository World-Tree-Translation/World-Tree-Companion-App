#pragma once
#include <3ds/types.h>

// Copies the game's most recently saved slot into a bug bundle, as <dir>/save/{Data, mini, system,
// slot.txt}: the same neutral names as the application's save library, so the team can import it.
//
// The slot is chosen by the save's own clock: each DataN holds, at SAVE_STAMP_OFFSET, the moment
// it was written as a decimal u64 YYYYMMDDhhmmss + 4 digits (2026-07-18 21:31:47 =
// 202607182131470712); `system` +0x1800 repeats the stamp of the last slot written. Measured on
// 277 saves on 2026-11-01. The archive is the game's own ARCHIVE_SAVEDATA, opened read-only from
// the plugin's fs session while the game is paused by the menu.
//
// Returns true when a slot was copied. `summary` (always filled) is one short line for the menu
// message: "slot 2, saved 2026-07-18 21:31" or the reason nothing was copied.
bool SaveGrab_Latest(const char *dir, char *summary, u32 summarySize);
