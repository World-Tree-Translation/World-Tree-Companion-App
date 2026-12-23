#pragma once
#include <3ds/types.h>

// Read-only walks of the game's free-list heaps (allocator FUN_0010e5d8 / 0x55E928), shared by the
// memory history (memhist.h, every build), the crash and manual reports (memreport.h) and the debug
// memory watch (memwatch.h, `make MEMWATCH=1`).
//
// Heap object (the arena at 0x7F4F20 holds them, UIMem_BuildArena FUN_00102ef8):
//   +0x04 usable size, +0x08 alignment, +0x0C block header size (0x1C), +0x10 start,
//   +0x14 sentinel block, whose next-free (+0x0C, i.e. heap+0x20) is the head of the free list.
// Block (header 0x1C, then the data):
//   +0x00 previous physical, +0x04 next physical (the sentinel after the last block),
//   +0x08 previous free, +0x0C next free, +0x10 data size | 0x80000000 when in use.
//   The blocks tile the heap: sum(0x1C + size) == heap size (proved in Azahar on 2026-12-22,
//   dqxi-notes/project-log/captures/2026-12-22_calasmos_h10m/INDEX.md).
// Pointer returned by the allocator, p: [p-8] = block, [p-4] = heap object (p = block + 0x1C for an
// alignment <= 4). Objects made through MemMgr_AllocAligned (0x109DC8): q = p + 8, [p] = the
// allocator (inside the arena), [p+4] = p, and the object's vtable is [p+8].
//
// The game's threads change these lists while we read them. Every pointer is checked against the
// heap's bounds BEFORE it is followed, and the number of nodes is capped: a list that changed under
// us is reported (HW_TORN) and dropped, never followed outside the heap. Nothing is allocated and
// nothing is written: the free walk is safe inside the exception handler.

#define HW_ARENA        0x007F4F20u
#define HW_HDR          0x1Cu
#define HW_USED         0x80000000u

enum {
    HW_OK = 0,          // walk complete and consistent with the heap's bounds
    HW_ABSENT,          // heap object not built yet (or not the expected heap)
    HW_TORN,            // a pointer or a size outside the heap: the list changed under us
    HW_CAPPED           // node cap reached (huge list, or a loop): values are a lower bound
};

// The heaps of the arena. size 0: set by the game, not checked. alt: the size before the kit grew
// the heap (older builds), also accepted.
typedef struct { const char *name; u32 off; u32 size; u32 alt; } HwHeapDef;

enum { HWH_MAIN = 0, HWH_H44M, HWH_H10M, HWH_H3M, HWH_H1M75, HWH_H256K, HWH_H160K, HWH_FBA, HWH_FBB,
       HW_N_HEAPS };
extern const HwHeapDef g_hwHeaps[HW_N_HEAPS];

// One free-list walk: total free bytes, biggest free block, number of free blocks.
typedef struct { u32 free, big, n; u8 st; } HwFree;

// Heap bounds already proved readable (one per heap and per caller): spares the system calls on
// the next walks. Zero it to start; NULL to check every time (exception handler).
typedef struct { u32 base, size; } HwSeen;

// Walks the free list of the heap object at `desc`. sizeA/sizeB: accepted sizes (sizeA 0 = any).
u8 HeapWalk_Free(u32 desc, u32 sizeA, u32 sizeB, u32 maxNodes, HwSeen *seen, HwFree *out);

// Same, by index in g_hwHeaps.
u8 HeapWalk_FreeDef(u32 heap, u32 maxNodes, HwSeen *seen, HwFree *out);

// ---- full walk (every block, in address order) -------------------------------------------------
enum { HWK_FREE = 0, HWK_RAW, HWK_MEMMGR };     // block kinds

typedef struct { u32 addr, size, key; u8 kind; } HwBlock;
#define HW_TOP_FREE  8
#define HW_TOP_USED  16

typedef struct {
    u32 desc, base, size;
    u32 blocks, usedBlocks, freeBlocks;
    u32 usedBytes, freeBytes, bigFree;
    u32 memmgrBlocks, memmgrBytes, rawBlocks, rawBytes;
    u32 sum;                    // sum of (0x1C + size): equals `size` when the heap is whole
    u32 gaps;                   // next physical != this block's end
    u32 prevMismatch;           // previous physical != the block walked before (counted, not fatal)
    u32 tornAt;                 // address of the block where the walk stopped (HW_TORN / HW_CAPPED)
    u8  st;
    bool consistent;            // st == HW_OK, no gap, sum == size, last next = sentinel
    HwBlock topFree[HW_TOP_FREE];   // biggest blocks, biggest first
    HwBlock topUsed[HW_TOP_USED];
} HwFull;

// key of a used block: the vtable of a MemMgr object, or the first data word of a raw block, when
// it points into the game's code/data (0x100000..0x800000); otherwise HWKEY_NOVT.
#define HWKEY_NOVT  0u

typedef void (*HwBlockFn)(void *ctx, const HwBlock *b);

// Walks the physical list. `fn` (may be NULL) is called for every block. Bounded by maxBlocks.
u8 HeapWalk_Full(u32 desc, u32 sizeA, u32 sizeB, u32 maxBlocks, HwBlockFn fn, void *ctx, HwFull *out);

// ---- occupancy by vtable ----------------------------------------------------------------------
typedef struct { u32 key; u32 count; u32 bytes; u8 kind; } HwGroup;
typedef struct {
    HwGroup *e;
    u32 cap, n;
    u32 otherCount, otherBytes;  // groups beyond `cap`
} HwGroups;

void HeapWalk_GroupInit(HwGroups *g, HwGroup *storage, u32 cap);
void HeapWalk_GroupAdd(HwGroups *g, const HwBlock *b);     // used blocks only; free ones ignored
void HeapWalk_GroupSort(HwGroups *g);                       // biggest total first

// A HwBlockFn that feeds a HwGroups.
void HeapWalk_GroupFn(void *ctx, const HwBlock *b);

// ---- memory access ----------------------------------------------------------------------------
// On the console: a plain read of the game's memory. In the host tests (DQXI_PLUGIN_HOST): the test
// driver's synthetic memory, which fails the test on any read outside what it mapped.
#ifdef DQXI_PLUGIN_HOST
u32  HwHostRead32(u32 addr);
#define HW_RD(a) HwHostRead32(a)
#else
#define HW_RD(a) (*(volatile u32 *)(a))
#endif

// True when [addr, addr+len) is mapped and readable (svcQueryMemory on the console, the driver's
// map in the host tests).
bool HeapWalk_RangeReadable(u32 addr, u32 len);
