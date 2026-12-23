#ifndef DQXI_PLUGIN_HOST
#include <3ds.h>
#endif
#include <string.h>
#include "heapwalk.h"

// See heapwalk.h for the layout. Offsets: UIMem_BuildArena (FUN_00102ef8), Ghidra 2026-10-30;
// block pools and fall-back heaps: dqxi-notes/re/GLYPH_BUDGET_RE.md; h10m and the block header:
// dqxi-notes/project-log/2026-12-22_CRASH_CALASMOS_LP5.md.
//
// The lines marked GUARD are the bounds checks the host tests break on purpose (mutation): each
// must make tests/host/run_memwalk.sh fail when removed.

const HwHeapDef g_hwHeaps[HW_N_HEAPS] = {
    { "main",  0x00C, 0x0200000, 0         },
    { "h44m",  0x0CC, 0x2E00000, 0x2C00000 },  // + 2 MB since the kit's HEAP44_GROW (issue #23)
    { "h10m",  0x03C, 0x0B60000, 0x0A60000 },  // + 1 MB since the kit's H10M_GROW (layerpatches#5)
    { "h3m",   0x0FC, 0x0300000, 0         },
    { "h1m75", 0x12C, 0x01C0000, 0         },
    { "h256k", 0x06C, 0x0040000, 0         },
    { "h160k", 0x09C, 0x0028000, 0         },
    { "fbA",   0x1A8, 0,         0         },  // fall-back heap of block pool A
    { "fbB",   0x224, 0,         0         },  // fall-back heap of block pool B (bug #12)
};

// The heap object, its size and its bounds. Returns HW_OK or HW_ABSENT.
static u8 check_desc(u32 desc, u32 sizeA, u32 sizeB, HwSeen *seen, u32 *base, u32 *size)
{
    *size = HW_RD(desc + 4);
    *base = HW_RD(desc + 0x10);
    if (HW_RD(desc + 0x0C) != HW_HDR || *size < HW_HDR) return HW_ABSENT;
    if (sizeA && *size != sizeA && (!sizeB || *size != sizeB)) return HW_ABSENT;
    if ((*base & 3) || *base + *size < *base) return HW_ABSENT;
    if (seen && seen->base == *base && seen->size == *size) return HW_OK;
    if (!HeapWalk_RangeReadable(*base, *size)) return HW_ABSENT;
    if (seen) { seen->base = *base; seen->size = *size; }
    return HW_OK;
}

u8 HeapWalk_Free(u32 desc, u32 sizeA, u32 sizeB, u32 maxNodes, HwSeen *seen, HwFree *out)
{
    u32 base, size, end, sentinel, cur, w, sz, n = 0;

    memset(out, 0, sizeof(*out));
    out->st = check_desc(desc, sizeA, sizeB, seen, &base, &size);
    if (out->st != HW_OK) return out->st;
    end = base + size;
    sentinel = desc + 0x14;
    cur = HW_RD(desc + 0x20);
    while (cur != sentinel) {
        if (n >= maxNodes) { out->st = HW_CAPPED; break; }                         // GUARD:cap
        if ((cur & 3) || cur < base || cur > end - HW_HDR) { out->st = HW_TORN; break; }   // GUARD:bound
        w = HW_RD(cur + 0x10);
        sz = w & ~HW_USED;
        if (w & HW_USED) { out->st = HW_TORN; break; }         // a block in use on the free list
        if (sz > end - cur - HW_HDR) { out->st = HW_TORN; break; }                 // GUARD:size
        out->free += sz;
        if (out->free > size) { out->st = HW_TORN; break; }    // more free than the heap: a loop
        if (sz > out->big) out->big = sz;
        n++;
        cur = HW_RD(cur + 0x0C);
    }
    out->n = n;
    return out->st;
}

u8 HeapWalk_FreeDef(u32 heap, u32 maxNodes, HwSeen *seen, HwFree *out)
{
    const HwHeapDef *d = &g_hwHeaps[heap];
    return HeapWalk_Free(HW_ARENA + d->off, d->size, d->alt, maxNodes, seen, out);
}

// ---- full walk --------------------------------------------------------------------------------
static bool plausible_vt(u32 v) { return v >= 0x00100000u && v < 0x00800000u; }

// Kind and key of a used block. Every word read lies inside the block [blk, blk + 0x1C + sz).
static void classify(u32 desc, u32 blk, u32 sz, HwBlock *b)
{
    u32 lim = blk + HW_HDR + sz, i, a, p = 0, w0;

    b->kind = HWK_RAW;
    b->key = HWKEY_NOVT;
    for (i = 5; i <= 10; i++) {            // [p-8] = block, [p-4] = heap (larger alignments: later)
        a = blk + 4 * i;
        if (a + 8 > lim) break;
        if (HW_RD(a) == blk && HW_RD(a + 4) == desc) { p = a + 8; break; }
    }
    if (!p || p + 4 > lim) return;
    w0 = HW_RD(p);
    if (p + 12 <= lim && w0 >= 0x007F4F00u && w0 < 0x007F5400u && HW_RD(p + 4) == p) {
        b->kind = HWK_MEMMGR;              // MemMgr_AllocAligned: [p] = allocator, [p+4] = p
        w0 = HW_RD(p + 8);                 // the object's vtable
    }
    if (plausible_vt(w0)) b->key = w0;
}

static void keep_top(HwBlock *top, u32 cap, const HwBlock *b)
{
    u32 i;
    if (b->size <= top[cap - 1].size) return;
    for (i = cap - 1; i > 0 && top[i - 1].size < b->size; i--) top[i] = top[i - 1];
    top[i] = *b;
}

u8 HeapWalk_Full(u32 desc, u32 sizeA, u32 sizeB, u32 maxBlocks, HwBlockFn fn, void *ctx, HwFull *out)
{
    u32 base, size, end, sentinel, cur, prev = 0, nxt, w, sz;
    bool lastOk = false;
    HwBlock b;

    memset(out, 0, sizeof(*out));
    out->desc = desc;
    out->st = check_desc(desc, sizeA, sizeB, 0, &base, &size);
    out->base = base;
    out->size = size;
    if (out->st != HW_OK) return out->st;
    end = base + size;
    sentinel = desc + 0x14;
    cur = base;
    while (cur != sentinel) {
        if (out->blocks >= maxBlocks) { out->st = HW_CAPPED; break; }                     // GUARD:fcap
        if ((cur & 3) || cur < base || cur > end - HW_HDR) { out->st = HW_TORN; break; }  // GUARD:fbound
        w = HW_RD(cur + 0x10);
        sz = w & ~HW_USED;
        if (sz > end - cur - HW_HDR) { out->st = HW_TORN; break; }                        // GUARD:fsize
        nxt = HW_RD(cur + 4);
        if (out->blocks && HW_RD(cur) != prev) out->prevMismatch++;
        if (nxt == sentinel) lastOk = (cur + HW_HDR + sz == end);
        else if (nxt != cur + HW_HDR + sz) out->gaps++;
        b.addr = cur;
        b.size = sz;
        if (w & HW_USED) {
            classify(desc, cur, sz, &b);
            out->usedBlocks++;
            out->usedBytes += sz;
            if (b.kind == HWK_MEMMGR) { out->memmgrBlocks++; out->memmgrBytes += sz; }
            else { out->rawBlocks++; out->rawBytes += sz; }
            keep_top(out->topUsed, HW_TOP_USED, &b);
        } else {
            b.kind = HWK_FREE;
            b.key = HWKEY_NOVT;
            out->freeBlocks++;
            out->freeBytes += sz;
            if (sz > out->bigFree) out->bigFree = sz;
            keep_top(out->topFree, HW_TOP_FREE, &b);
        }
        out->sum += HW_HDR + sz;
        out->blocks++;
        if (fn) fn(ctx, &b);
        prev = cur;
        // The physical list goes up in address order: anything else would loop or leave the heap.
        if (nxt != sentinel && nxt <= cur) { out->st = HW_TORN; cur = nxt; break; }       // GUARD:order
        cur = nxt;
    }
    if (out->st != HW_OK) out->tornAt = cur;
    out->consistent = out->st == HW_OK && lastOk && out->gaps == 0 && out->sum == size;
    return out->st;
}

// ---- groups -----------------------------------------------------------------------------------
void HeapWalk_GroupInit(HwGroups *g, HwGroup *storage, u32 cap)
{
    g->e = storage;
    g->cap = cap;
    g->n = 0;
    g->otherCount = 0;
    g->otherBytes = 0;
}

void HeapWalk_GroupAdd(HwGroups *g, const HwBlock *b)
{
    u32 i;
    if (b->kind == HWK_FREE) return;
    for (i = 0; i < g->n; i++) {
        if (g->e[i].key == b->key && g->e[i].kind == b->kind) {
            g->e[i].count++;
            g->e[i].bytes += b->size;
            return;
        }
    }
    if (g->n >= g->cap) { g->otherCount++; g->otherBytes += b->size; return; }
    g->e[g->n].key = b->key;
    g->e[g->n].kind = b->kind;
    g->e[g->n].count = 1;
    g->e[g->n].bytes = b->size;
    g->n++;
}

void HeapWalk_GroupSort(HwGroups *g)
{
    u32 i, j;
    HwGroup t;
    for (i = 1; i < g->n; i++) {
        t = g->e[i];
        for (j = i; j > 0 && g->e[j - 1].bytes < t.bytes; j--) g->e[j] = g->e[j - 1];
        g->e[j] = t;
    }
}

void HeapWalk_GroupFn(void *ctx, const HwBlock *b)
{
    HeapWalk_GroupAdd((HwGroups *)ctx, b);
}

// ---- memory access ----------------------------------------------------------------------------
#ifndef DQXI_PLUGIN_HOST
// Every mapping the range crosses must be readable. A few system calls; callers keep the answer
// (HwSeen) so the once-a-second history makes none once the heaps are built.
bool HeapWalk_RangeReadable(u32 addr, u32 len)
{
    MemInfo mi;
    PageInfo pi;
    u32 a = addr, end = addr + len, i;

    if (!len || end < addr) return false;
    for (i = 0; i < 64 && a < end; i++) {
        if (R_FAILED(svcQueryMemory(&mi, &pi, a))) return false;
        if (mi.state == MEMSTATE_FREE || !(mi.perm & MEMPERM_READ)) return false;
        if (mi.base_addr + mi.size <= a) return false;
        a = mi.base_addr + mi.size;
    }
    return a >= end;
}
#endif
