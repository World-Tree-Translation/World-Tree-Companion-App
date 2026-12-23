#pragma once
#include <3ds/types.h>
#include "crash_handler.h"
#include "env_check.h"

// "Dump window state" (menu). Writes /3ds/dqxi-installer/reports/plugin/report_<stamp>_manual/
// in the Azahar DQXI tap's format so the translation kit reads it as a tap report:
//   report.json     same keys, order and formatting as menu_tap.cpp WriteBundle (reason "manual")
//   window_raw.txt  0x100-byte head of each live layout object + one-hop pointer chase (tap format)
//   screen.png      both screens (top 400x240 above bottom 320x240, centred), captured before the
//                   plugin menu was drawn
// plus plugin.txt, which the tap does not have: everything else a hacker needs (message pages
// decoded, archives found, scan statistics, patch state).
//
// plus memory.txt, mem_history.tsv and h10m_blocks.tsv (memreport.h), and the "heap_memory" key
// of report.json: the game's heaps, the RAM history and the full walk of h10m.
//
// plus dqxi_tap_session_<stamp>.jsonl, the tap's own journal format, which is what carries the
// measured sizes and the build fingerprint to the kit (see session_journal.h).
//
// Hook-free: `screen` and `layouts` come from a heap scan, with the size and font size of every
// text box; only `packs` and `last_file` stay empty, the tap filling those from hooks. On a menu
// dump `regs`/`pc`/`lr` are zero, there being no faulting thread.
// Must run on the plugin thread while the game is paused (inside the plugin menu).
bool WindowDump_Write(const EnvReport *env, char *outDir, u32 outSize);

// Same bundle after a fault, named report_<stamp>_crash/, with the registers, the code and stack
// words, the named zones, the symbols and the summary of the crash on top of the window state.
// Called from the plugin thread once CrashHandler_TakeSnapshot() returned a snapshot: the
// faulting thread is parked in the handler, so the game's memory is still there to be read.
bool WindowDump_WriteCrash(const EnvReport *env, const CrashSnapshot *crash);
