#pragma once
#include <3ds/types.h>
#include "fmt.h"
#include "heapwalk.h"

// Memory history, in RAM only (every build). Once a second the plugin thread walks the free lists
// of four heaps of the game and keeps:
//   * a ring of the last MH_LEN samples (about 5 minutes): free bytes, biggest free block, free
//     blocks, per heap, in KiB (floor), 28 bytes a sample, 8176 bytes in all;
//   * per heap, since the plugin started: the lowest biggest free block and the lowest free total
//     (exact bytes, with the time), the most free blocks seen, and how many samples were ok, torn,
//     capped or absent.
// Nothing is written to the SD card here: the history goes into the crash report (text, written
// by the handler), the crash bundle and the manual reports (memreport.h).
//
// layerpatches#5 (Calasmos, 2026-12-22): an allocation of 0x5FB10 bytes failed in h10m; the
// question is how h10m fills and fragments over a session, on the testers' consoles.
//
// Pure logic (no system call except through HeapWalk_RangeReadable): built for the host tests too.

#define MH_HEAPS       4            // main, h44m, h10m, fbB
#define MH_LEN         292          // samples kept (1 a second: 4 min 52 s)
#define MH_MAX_NODES   2048         // free blocks followed per heap and per sample (bounded cost)
#define MH_CRASH_ROWS  10           // history rows in the text crash report

extern const u8 g_mhHeap[MH_HEAPS];  // indices in g_hwHeaps

typedef struct {
    u16 t;                          // seconds since the plugin started, modulo 65536
    u8  st;                         // 2 bits per heap: HW_OK / HW_ABSENT / HW_TORN / HW_CAPPED
    u8  rsv;
    u16 v[MH_HEAPS][3];             // free KiB, biggest free KiB, free blocks (saturated at 65535)
} MhEntry;

typedef struct {
    u32 bigMin, bigMinT;            // lowest biggest free block (bytes) and when (t, seconds)
    u32 freeMin, freeMinT;          // lowest free total
    u32 nMax, nMaxT;                // most free blocks
    u32 ok, torn, capped, absent;   // samples by state
    HwFree last;                    // the latest sample, exact
} MhMin;

void MemHist_Reset(u64 startMs);               // empties the ring; startMs = osGetTime() at boot
void MemHist_Push(u32 t, const HwFree s[MH_HEAPS]);   // records one sample taken at t seconds
void MemHist_Sample(u32 t);                    // walks the four heaps, then MemHist_Push

u32  MemHist_Count(void);                      // samples in the ring (<= MH_LEN)
u32  MemHist_Total(void);                      // samples since the start
const MhEntry *MemHist_At(u32 i);              // i = 0: oldest kept; NULL past the end
u32  MemHist_TimeOf(const MhEntry *e);         // full t (seconds) of a ring entry
const MhMin *MemHist_Min(u32 h);               // h < MH_HEAPS
u64  MemHist_StartMs(void);

// ---- text, through Fmt (no allocation, no libc formatting: usable in the exception handler) -----
// "main", "h44m"... the state letter: k (ok), - (absent), T (torn), C (capped).
char MemHist_StateChar(u8 st);

// mem_history.tsv: comment line, header, then one row per sample, oldest first (last `rows` only).
void MemHist_FormatTsv(Fmt *f, u32 rows);

// The lowest values since the start, one line per heap.
void MemHist_FormatMin(Fmt *f);

// One line per heap of a set of free walks (`label` heads each line).
void MemHist_FormatFree(Fmt *f, const char *label, const HwFree s[MH_HEAPS]);

// Exception handler: walks the four heaps now (no cached bounds), keeps the result for the bundle
// (MemHist_AtCrash), and writes the [memory] section of the crash report: the heaps at the crash,
// the lowest values, the last MH_CRASH_ROWS samples.
void MemHist_CrashSection(Fmt *f, u64 nowMs);
const HwFree *MemHist_AtCrash(void);           // NULL until MemHist_CrashSection ran

// The full walk of a heap, as text: summary, consistency check, biggest blocks, occupancy by vtable.
void MemHist_FormatWalk(Fmt *f, const char *name, const HwFull *w, const HwGroups *g, u32 maxGroups);

// One TSV row per block (address, size, state, kind, key): a HwBlockFn whose ctx is a Fmt.
void MemHist_BlockRow(void *ctx, const HwBlock *b);
