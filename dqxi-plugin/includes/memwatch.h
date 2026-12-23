#pragma once
#include <3ds/types.h>

// Memory watch (debug build only, `make MEMWATCH=1`): samples the game's free memory twice a second
// and appends one TSV line per sample to plugin/mem_<time>.tsv. Issue #14 (2026-10-29): the 3D
// scene of the top screen came out broken on a New 3DS, plugin loaded; the question is which pool
// runs short, and whether the 5 MiB Luma takes from the game for the plugin is the cause.
//
// What is read (game memory, read-only, every pointer bounds-checked before it is followed: the
// game changes these lists while we walk them, a torn walk is reported, never followed):
// * the system: APPLICATION region used (svcGetSystemInfo 0,1), memory announced to the game
//   (config page 0x1FF80040, lowered by Luma for the plugin), the plugin's own heap (mallinfo);
// * the game's memory arena at 0x7F4F20, built once by UIMem_BuildArena (FUN_00102ef8):
//   - 7 free-list heaps (FUN_0010e5d8) at +0x0C (2 MiB main), +0xCC (44 MiB), +0x3C (10.4 MiB),
//     +0xFC (3 MiB), +0x12C (1.75 MiB), +0x6C (256 KiB), +0x9C (160 KiB): free bytes, biggest
//     free block (what decides whether an allocation succeeds), free blocks;
//   - two fixed-size block pools (+0x154 "A", +0x1D0 "B", 5 classes each) and their fall-back
//     heaps (+0x1A8, +0x224): free blocks per class, fall-back free / biggest (bug #12 of July);
//   - VRAM: list allocators (FUN_001082ac) at +0x254 (VRAM A, 0x1F000000) and +0x284 / +0x304
//     (VRAM B), slot allocators (FUN_00108510) at +0x2B4 (9 x 0x37000) and +0x2DC (4 x 0x50800).
//     For the list allocators both lists are logged raw (sum, biggest, nodes): at boot the list
//     at +0x10 holds one node spanning the whole region, which says it is the FREE list.
//
// The menu entry "Memory now / lowest" shows the current and lowest values of the main ones.
// The free-list walk is shared with the memory history of every build (heapwalk.h, memhist.h):
// a list with more than 40000 free blocks (or a loop) is marked C (capped) in the TSV.

#ifdef DQXI_MEMWATCH

void MemWatch_Init(void);                 // opens the TSV file (header line)
void MemWatch_Tick(u32 ticks);            // call every loop turn (20 ms): samples every 25 ticks
void MemWatch_Flush(void);                // appends the buffered lines (exit, sleep, menu)
void MemWatch_Show(void);                 // menu page (game paused, overlay open)

#endif
