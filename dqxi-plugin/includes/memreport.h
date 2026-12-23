#pragma once
#include <3ds/types.h>
#include "heapwalk.h"
#include "memhist.h"
#include "textbuf.h"

// The memory history (memhist.h) on the console: the once-a-second sampler, and what goes into
// the reports. Plugin thread only (it allocates and formats with vsnprintf), except where noted.
//
// Every report folder gets, on top of its usual files:
//   memory.txt        the heaps now, at the crash (crash only), lowest values since the start,
//                     the full walk of h10m (every block, consistency check, occupancy by vtable)
//   mem_history.tsv   the ring: one row a second for the last ~5 minutes
//   h10m_blocks.tsv   one row per block of h10m, in address order
// and report.json (report_*_crash, report_*_manual) one more key, "heap_memory".
// Nothing is written to the SD card between reports.

void MemReport_Init(void);                 // at boot: starts the history
void MemReport_Tick(void);                 // once a second from ThreadMain: one sample, timed

#define MR_GROUPS_MAX   256                // distinct vtables kept by the full walk
#define MR_FULL_MAX     65536u             // blocks followed by the full walk

typedef struct {
    HwFree    now[MH_HEAPS];               // fresh free walks (the game may be running)
    HwFull    walk;                        // full walk of h10m
    HwGroups  groups;
    HwGroup  *storage;                     // malloc'd, NULL when out of memory
    u32       walkMs;
} MemReport;

void MemReport_Collect(MemReport *m);
void MemReport_WriteFiles(const MemReport *m, const char *dir, bool crash);
void MemReport_Json(TextBuf *o, const MemReport *m, bool crash);   // the value of "heap_memory"
void MemReport_Free(MemReport *m);

// Menu page: free memory now and lowest seen (game paused, overlay open).
void MemReport_Show(void);

// "12.3M" / "456K" (8 bytes with the NUL).
void MemReport_K(char out[8], u32 bytes);
