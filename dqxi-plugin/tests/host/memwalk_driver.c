// Host tests of the heap walks (sources/heapwalk.c) and of the memory history (sources/memhist.c).
//
// The game's memory is simulated: a few regions at the console's addresses (the arena around
// 0x7F4F20, heaps in the linear heap), filled by a builder that lays blocks out the way the game's
// allocator does (heapwalk.h). Any read outside a mapped region, or unaligned, is a failure: a walk
// must never follow a pointer it has not checked. Run by run_memwalk.sh, which also breaks each
// GUARD line of heapwalk.c in turn and requires this driver to fail (mutation).
//
// Exit code 0 = every check passed.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "heapwalk.h"
#include "memhist.h"
#include "fmt.h"

// ---- simulated memory -------------------------------------------------------------------------
typedef struct { u32 lo, hi; u8 *mem; } Region;
static Region s_reg[8];
static int    s_nreg;
static u32    s_violations;
static u32    s_firstBad;
static u32    s_failures, s_checks;

static void map_region(u32 lo, u32 size)
{
    s_reg[s_nreg].lo = lo;
    s_reg[s_nreg].hi = lo + size;
    s_reg[s_nreg].mem = (u8 *)calloc(1, size);
    if (!s_reg[s_nreg].mem) { fprintf(stderr, "out of memory\n"); exit(2); }
    s_nreg++;
}

static u8 *where(u32 a, u32 len)
{
    int i;
    for (i = 0; i < s_nreg; i++)
        if (a >= s_reg[i].lo && a + len <= s_reg[i].hi && a + len >= a) return s_reg[i].mem + (a - s_reg[i].lo);
    return 0;
}

u32 HwHostRead32(u32 a)
{
    u8 *p = (a & 3) ? 0 : where(a, 4);
    if (!p) { if (!s_violations++) s_firstBad = a; return 0; }
    return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}

bool HeapWalk_RangeReadable(u32 addr, u32 len)
{
    return len && where(addr, len) != 0;
}

static void wr(u32 a, u32 v)
{
    u8 *p = where(a, 4);
    if (!p) { fprintf(stderr, "test bug: write to unmapped 0x%08X\n", a); exit(2); }
    p[0] = (u8)v; p[1] = (u8)(v >> 8); p[2] = (u8)(v >> 16); p[3] = (u8)(v >> 24);
}

static u32 rdt(u32 a) { u32 v; u32 save = s_violations; v = HwHostRead32(a); s_violations = save; return v; }

#define CHECK(cond, ...) do { s_checks++; if (!(cond)) { s_failures++; printf("FAIL %s:%d: ", __func__, __LINE__); \
                              printf(__VA_ARGS__); printf("\n"); } } while (0)
#define NO_VIOLATION() do { CHECK(s_violations == 0, "%u read(s) outside the mapped memory, first at 0x%08X", \
                                  s_violations, s_firstBad); s_violations = 0; } while (0)

// ---- heap builder (the game's layout, heapwalk.h) ---------------------------------------------
#define ALLOC_OBJ  0x007F526Cu     // root+0x344: the MemMgr allocator of h10m
enum { B_FREE, B_RAW, B_MM };
typedef struct { u32 size; int kind; u32 vt; } Spec;
typedef struct { u32 desc, base, size, n; u32 addr[8192]; } Syn;

// Lays the blocks out from the start; the LAST spec's size is ignored: it takes the rest.
static void build(Syn *h, u32 desc, u32 base, u32 size, const Spec *sp, u32 n)
{
    u32 i, a = base, sentinel = desc + 0x14, lastFree = sentinel, sz, p;

    h->desc = desc; h->base = base; h->size = size; h->n = n;
    wr(desc + 4, size); wr(desc + 8, 4); wr(desc + 0x0C, HW_HDR); wr(desc + 0x10, base);
    wr(sentinel + 0x08, sentinel); wr(sentinel + 0x0C, sentinel);
    for (i = 0; i < n; i++) {
        sz = (i + 1 == n) ? base + size - a - HW_HDR : sp[i].size;
        h->addr[i] = a;
        wr(a + 0x00, i ? h->addr[i - 1] : sentinel);
        wr(a + 0x04, (i + 1 == n) ? sentinel : a + HW_HDR + sz);
        wr(a + 0x10, sz | (sp[i].kind == B_FREE ? 0 : HW_USED));
        if (sp[i].kind == B_FREE) {
            wr(a + 0x08, lastFree);
            wr(lastFree + 0x0C, a);         // sentinel+0x0C is desc+0x20: the head
            lastFree = a;
        } else {
            wr(a + 0x08, 0); wr(a + 0x0C, 0);
            wr(a + 0x14, a); wr(a + 0x18, desc);   // [p-8] = block, [p-4] = heap
            p = a + HW_HDR;
            if (sp[i].kind == B_MM && sz >= 12) { wr(p, ALLOC_OBJ); wr(p + 4, p); wr(p + 8, sp[i].vt); }
            else if (sp[i].kind == B_RAW && sz >= 4) wr(p, sp[i].vt);
        }
        a += HW_HDR + sz;
    }
    wr(lastFree + 0x0C, sentinel);
    wr(sentinel + 0x08, lastFree);
}

static void clear(u32 lo, u32 size) { u8 *p = where(lo, size); if (p) memset(p, 0, size); }

// Test heap: 2 MiB in the linear heap, its object at a free spot of the simulated arena.
#define T_DESC  (HW_ARENA + 0x400)
#define T_BASE  0x36000000u
#define T_SIZE  0x200000u

// ---- free walk --------------------------------------------------------------------------------
static void test_free_correct(void)
{
    static Syn h;
    Spec sp[] = { {0x100, B_RAW, 0}, {0x2000, B_FREE, 0}, {0x40, B_MM, 0x766568}, {0x5FB20, B_FREE, 0},
                  {0x800, B_RAW, 0x78122C}, {0x10, B_FREE, 0}, {0x1000, B_MM, 0}, {0, B_FREE, 0} };
    HwFree s;
    u32 last;
    clear(T_BASE, T_SIZE);
    build(&h, T_DESC, T_BASE, T_SIZE, sp, 8);
    last = T_SIZE - (0x100 + 0x2000 + 0x40 + 0x5FB20 + 0x800 + 0x10 + 0x1000) - 8 * HW_HDR;
    CHECK(HeapWalk_Free(T_DESC, T_SIZE, 0, 2048, 0, &s) == HW_OK, "st=%u", s.st);
    CHECK(s.n == 4, "n=%u", s.n);
    CHECK(s.free == 0x2000 + 0x5FB20 + 0x10 + last, "free=0x%X", s.free);
    CHECK(s.big == (last > 0x5FB20 ? last : 0x5FB20), "big=0x%X", s.big);
    NO_VIOLATION();
    // accepted sizes: the alternative one, any (0), and a refusal
    CHECK(HeapWalk_Free(T_DESC, 0x123000, T_SIZE, 2048, 0, &s) == HW_OK, "alt size refused");
    CHECK(HeapWalk_Free(T_DESC, 0, 0, 2048, 0, &s) == HW_OK, "any size refused");
    CHECK(HeapWalk_Free(T_DESC, 0x123000, 0, 2048, 0, &s) == HW_ABSENT, "wrong size accepted");
    CHECK(HeapWalk_Free(HW_ARENA + 0x500, 0, 0, 2048, 0, &s) == HW_ABSENT, "empty object not absent");
    NO_VIOLATION();
}

static void test_free_torn(void)
{
    static Syn h;
    Spec sp[] = { {0x100, B_FREE, 0}, {0x200, B_RAW, 0}, {0x300, B_FREE, 0}, {0x400, B_RAW, 0}, {0, B_FREE, 0} };
    HwFree s;
    u32 save;

    clear(T_BASE, T_SIZE);
    build(&h, T_DESC, T_BASE, T_SIZE, sp, 5);
    // next free pointing out of everything mapped
    save = rdt(h.addr[0] + 0x0C);
    wr(h.addr[0] + 0x0C, 0x50000000u);
    CHECK(HeapWalk_Free(T_DESC, T_SIZE, 0, 2048, 0, &s) == HW_TORN, "out of heap: st=%u", s.st);
    NO_VIOLATION();
    // next free just below the heap, and misaligned inside it
    wr(h.addr[0] + 0x0C, T_BASE - 0x20);
    CHECK(HeapWalk_Free(T_DESC, T_SIZE, 0, 2048, 0, &s) == HW_TORN, "below heap: st=%u", s.st);
    wr(h.addr[0] + 0x0C, h.addr[2] + 2);
    CHECK(HeapWalk_Free(T_DESC, T_SIZE, 0, 2048, 0, &s) == HW_TORN, "misaligned: st=%u", s.st);
    // header straddling the end of the heap
    wr(h.addr[0] + 0x0C, T_BASE + T_SIZE - 8);
    CHECK(HeapWalk_Free(T_DESC, T_SIZE, 0, 2048, 0, &s) == HW_TORN, "header past the end: st=%u", s.st);
    NO_VIOLATION();
    wr(h.addr[0] + 0x0C, save);
    CHECK(HeapWalk_Free(T_DESC, T_SIZE, 0, 2048, 0, &s) == HW_OK, "restored: st=%u", s.st);
    // a block in use on the free list
    wr(h.addr[2] + 0x10, 0x300 | HW_USED);
    CHECK(HeapWalk_Free(T_DESC, T_SIZE, 0, 2048, 0, &s) == HW_TORN, "used block on free list: st=%u", s.st);
    wr(h.addr[2] + 0x10, 0x300);
    // a size running past the end of the heap (the last free block, slightly too big)
    save = rdt(h.addr[4] + 0x10);
    wr(h.addr[4] + 0x10, save + 0x100);
    CHECK(HeapWalk_Free(T_DESC, T_SIZE, 0, 2048, 0, &s) == HW_TORN, "size past the end: st=%u", s.st);
    wr(h.addr[4] + 0x10, save);
    // a node in the middle of the heap whose fields are garbage: next = 0
    wr(h.addr[2] + 0x0C, 0);
    CHECK(HeapWalk_Free(T_DESC, T_SIZE, 0, 2048, 0, &s) == HW_TORN, "next=0: st=%u", s.st);
    NO_VIOLATION();
}

static void test_free_loop(void)
{
    static Syn h;
    static Spec sp[64];
    HwFree s;
    u32 i;

    for (i = 0; i < 64; i++) { sp[i].size = 0x10; sp[i].kind = (i & 1) ? B_RAW : B_FREE; sp[i].vt = 0; }
    sp[63].kind = B_FREE;
    clear(T_BASE, T_SIZE);
    build(&h, T_DESC, T_BASE, T_SIZE, sp, 64);
    // small blocks in a loop: the cap stops it (the free total stays under the heap size)
    wr(h.addr[10] + 0x0C, h.addr[2]);
    CHECK(HeapWalk_Free(T_DESC, T_SIZE, 0, 2048, 0, &s) == HW_CAPPED, "small loop: st=%u", s.st);
    CHECK(s.n == 2048, "small loop: n=%u", s.n);
    // a loop through the big last block: the free total passes the heap size first
    wr(h.addr[10] + 0x0C, h.addr[12]);
    wr(h.addr[62] + 0x0C, h.addr[63]);
    wr(h.addr[63] + 0x0C, h.addr[0]);
    CHECK(HeapWalk_Free(T_DESC, T_SIZE, 0, 2048, 0, &s) == HW_TORN, "big loop: st=%u", s.st);
    // a self loop with a zero size: only the cap can stop it
    wr(h.addr[0] + 0x10, 0);
    wr(h.addr[0] + 0x0C, h.addr[0]);
    CHECK(HeapWalk_Free(T_DESC, T_SIZE, 0, 100, 0, &s) == HW_CAPPED, "zero-size self loop: st=%u", s.st);
    CHECK(s.n == 100, "zero-size self loop: n=%u", s.n);
    NO_VIOLATION();
}

static void test_free_cap(void)
{
    static Syn h;
    static Spec sp[6001];
    HwFree s;
    u32 i;

    for (i = 0; i < 6001; i++) { sp[i].size = 0x20; sp[i].kind = (i & 1) ? B_RAW : B_FREE; sp[i].vt = 0; }
    clear(T_BASE, T_SIZE);
    build(&h, T_DESC, T_BASE, T_SIZE, sp, 6001);        // 3001 free blocks
    CHECK(HeapWalk_Free(T_DESC, T_SIZE, 0, 2048, 0, &s) == HW_CAPPED, "cap 2048: st=%u", s.st);
    CHECK(s.n == 2048 && s.free == 2048 * 0x20, "cap 2048: n=%u free=0x%X", s.n, s.free);
    CHECK(HeapWalk_Free(T_DESC, T_SIZE, 0, 4096, 0, &s) == HW_OK, "cap 4096: st=%u", s.st);
    CHECK(s.n == 3001, "cap 4096: n=%u", s.n);
    NO_VIOLATION();
}

static void test_seen_cache(void)
{
    static Syn h;
    Spec sp[] = { {0x100, B_RAW, 0}, {0, B_FREE, 0} };
    HwSeen seen = { 0, 0 };
    HwFree s;
    clear(T_BASE, T_SIZE);
    build(&h, T_DESC, T_BASE, T_SIZE, sp, 2);
    CHECK(HeapWalk_Free(T_DESC, T_SIZE, 0, 2048, &seen, &s) == HW_OK, "st=%u", s.st);
    CHECK(seen.base == T_BASE && seen.size == T_SIZE, "bounds not kept");
    // a heap object pointing at memory that is not mapped is absent, never walked
    wr(T_DESC + 0x10, 0x60000000u);
    CHECK(HeapWalk_Free(T_DESC, T_SIZE, 0, 2048, &seen, &s) == HW_ABSENT, "unmapped heap: st=%u", s.st);
    wr(T_DESC + 0x10, T_BASE);
    NO_VIOLATION();
}

// ---- full walk --------------------------------------------------------------------------------
static void test_full(void)
{
    static Syn h;
    Spec sp[] = { {0x100, B_RAW, 0}, {0x2000, B_FREE, 0}, {0x5FB10, B_MM, 0x766568}, {0x40, B_MM, 0x766568},
                  {0x800, B_RAW, 0x78122C}, {0x10, B_FREE, 0}, {0x1000, B_MM, 0}, {0x30, B_RAW, 0x12345678},
                  {0, B_FREE, 0} };
    static HwGroup store[8];
    HwGroups g;
    HwFull w;
    u32 i;

    clear(T_BASE, T_SIZE);
    build(&h, T_DESC, T_BASE, T_SIZE, sp, 9);
    HeapWalk_GroupInit(&g, store, 8);
    CHECK(HeapWalk_Full(T_DESC, T_SIZE, 0, 65536, HeapWalk_GroupFn, &g, &w) == HW_OK, "st=%u", w.st);
    CHECK(w.consistent, "not consistent: sum=0x%X gaps=%u", w.sum, w.gaps);
    CHECK(w.sum == T_SIZE && w.blocks == 9 && w.usedBlocks == 6 && w.freeBlocks == 3, "counts %u/%u/%u",
          w.blocks, w.usedBlocks, w.freeBlocks);
    CHECK(w.memmgrBlocks == 3 && w.memmgrBytes == 0x5FB10 + 0x40 + 0x1000, "memmgr %u 0x%X", w.memmgrBlocks, w.memmgrBytes);
    CHECK(w.rawBlocks == 3 && w.rawBytes == 0x100 + 0x800 + 0x30, "raw %u 0x%X", w.rawBlocks, w.rawBytes);
    CHECK(w.prevMismatch == 0, "prev mismatch %u", w.prevMismatch);
    CHECK(w.topUsed[0].size == 0x5FB10 && w.topUsed[0].kind == HWK_MEMMGR && w.topUsed[0].key == 0x766568,
          "top used 0x%X kind %u key 0x%X", w.topUsed[0].size, w.topUsed[0].kind, w.topUsed[0].key);
    HeapWalk_GroupSort(&g);
    CHECK(g.n == 4, "groups=%u", g.n);   // memmgr 766568, memmgr none, raw 78122C, raw none (0x12345678: not code)
    CHECK(g.e[0].key == 0x766568 && g.e[0].kind == HWK_MEMMGR && g.e[0].count == 2 && g.e[0].bytes == 0x5FB10 + 0x40,
          "group 0: key 0x%X kind %u count %u bytes 0x%X", g.e[0].key, g.e[0].kind, g.e[0].count, g.e[0].bytes);
    for (i = 1; i < g.n; i++) CHECK(g.e[i - 1].bytes >= g.e[i].bytes, "groups not sorted");
    for (i = 0; i < g.n; i++)
        if (g.e[i].kind == HWK_RAW && g.e[i].key == HWKEY_NOVT)
            CHECK(g.e[i].count == 2 && g.e[i].bytes == 0x130, "raw/none %u 0x%X", g.e[i].count, g.e[i].bytes);
    NO_VIOLATION();
    // group table overflow goes to "other"
    HeapWalk_GroupInit(&g, store, 1);
    HeapWalk_Full(T_DESC, T_SIZE, 0, 65536, HeapWalk_GroupFn, &g, &w);
    CHECK(g.n == 1 && g.otherCount == 4 && g.e[0].count == 2, "overflow: n=%u other=%u", g.n, g.otherCount);
    NO_VIOLATION();
}

static void test_full_torn(void)
{
    static Syn h;
    Spec sp[] = { {0x100, B_RAW, 0}, {0x200, B_FREE, 0}, {0x300, B_RAW, 0}, {0x400, B_FREE, 0}, {0, B_FREE, 0} };
    HwFull w;
    u32 save;

    clear(T_BASE, T_SIZE);
    build(&h, T_DESC, T_BASE, T_SIZE, sp, 5);
    save = rdt(h.addr[1] + 4);
    wr(h.addr[1] + 4, 0x50000000u);                       // next physical out of the map
    CHECK(HeapWalk_Full(T_DESC, T_SIZE, 0, 65536, 0, 0, &w) == HW_TORN && !w.consistent, "out: st=%u", w.st);
    NO_VIOLATION();
    wr(h.addr[1] + 4, h.addr[0]);                         // backwards: would loop
    CHECK(HeapWalk_Full(T_DESC, T_SIZE, 0, 65536, 0, 0, &w) == HW_TORN, "backwards: st=%u", w.st);
    wr(h.addr[1] + 4, h.addr[1]);                         // itself
    CHECK(HeapWalk_Full(T_DESC, T_SIZE, 0, 65536, 0, 0, &w) == HW_TORN, "self: st=%u", w.st);
    wr(h.addr[1] + 4, h.addr[3]);                         // skips a block: a gap, still in the heap
    CHECK(HeapWalk_Full(T_DESC, T_SIZE, 0, 65536, 0, 0, &w) == HW_OK && !w.consistent && w.gaps == 1,
          "gap: st=%u consistent=%d gaps=%u", w.st, w.consistent, w.gaps);
    wr(h.addr[1] + 4, save);
    wr(h.addr[3] + 0, 0x1234);                            // previous physical wrong: counted only
    CHECK(HeapWalk_Full(T_DESC, T_SIZE, 0, 65536, 0, 0, &w) == HW_OK && w.prevMismatch == 1 && w.consistent,
          "prev: st=%u mismatch=%u", w.st, w.prevMismatch);
    wr(h.addr[3] + 0, h.addr[2]);
    save = rdt(h.addr[4] + 0x10);
    wr(h.addr[4] + 0x10, save + 0x40);                    // the last block runs past the end
    CHECK(HeapWalk_Full(T_DESC, T_SIZE, 0, 65536, 0, 0, &w) == HW_TORN, "size past end: st=%u", w.st);
    wr(h.addr[4] + 0x10, save - 0x40);                    // ... or stops short of it
    CHECK(HeapWalk_Full(T_DESC, T_SIZE, 0, 65536, 0, 0, &w) == HW_OK && !w.consistent && w.sum == T_SIZE - 0x40,
          "short: st=%u consistent=%d", w.st, w.consistent);
    wr(h.addr[4] + 0x10, save);
    CHECK(HeapWalk_Full(T_DESC, T_SIZE, 0, 3, 0, 0, &w) == HW_CAPPED && w.blocks == 3, "cap: st=%u", w.st);
    CHECK(HeapWalk_Full(T_DESC, T_SIZE, 0, 65536, 0, 0, &w) == HW_OK && w.consistent, "restored");
    NO_VIOLATION();
}

// A used block too small for the allocator's words: classify reads inside the block only.
static void test_full_small_blocks(void)
{
    static Syn h;
    Spec sp[] = { {0x0, B_RAW, 0}, {0x4, B_MM, 0x766568}, {0x8, B_MM, 0x766568}, {0, B_RAW, 0} };
    HwFull w;
    clear(T_BASE, T_SIZE);
    build(&h, T_DESC, T_BASE, T_SIZE, sp, 4);
    CHECK(HeapWalk_Full(T_DESC, T_SIZE, 0, 65536, 0, 0, &w) == HW_OK && w.consistent, "st=%u", w.st);
    CHECK(w.memmgrBlocks == 0, "a 4/8-byte block taken for a MemMgr object (%u)", w.memmgrBlocks);
    NO_VIOLATION();
}

// ---- the history ------------------------------------------------------------------------------
static void fill(HwFree s[MH_HEAPS], u32 freeB, u32 big, u32 n, u8 st)
{
    u32 h;
    for (h = 0; h < MH_HEAPS; h++) { s[h].free = freeB + h; s[h].big = big + h; s[h].n = n + h; s[h].st = st; }
}

static void test_ring(void)
{
    HwFree s[MH_HEAPS];
    const MhEntry *e;
    const MhMin *m;
    u32 t, i;
    char canary[64 + 16];
    Fmt f;

    MemHist_Reset(0);
    CHECK(MemHist_Count() == 0 && MemHist_At(0) == 0, "not empty");
    for (t = 0; t < 1000; t++) {
        // the biggest block shrinks to its lowest at t = 500, then grows back
        u32 big = 0x100000 - (t < 500 ? t : 1000 - t) * 0x400;
        fill(s, 0x200000 - t * 0x100, big, 10 + t, HW_OK);
        if (t == 900) { fill(s, 1, 1, 1, HW_TORN); }      // a torn sample: never a minimum
        if (t == 901) { fill(s, 1, 1, 1, HW_CAPPED); }
        MemHist_Push(t, s);
    }
    CHECK(MemHist_Count() == MH_LEN && MemHist_Total() == 1000, "count %u total %u", MemHist_Count(), MemHist_Total());
    e = MemHist_At(0);
    CHECK(e && MemHist_TimeOf(e) == 1000 - MH_LEN, "oldest t=%u", e ? MemHist_TimeOf(e) : 0);
    e = MemHist_At(MH_LEN - 1);
    CHECK(e && MemHist_TimeOf(e) == 999, "newest t=%u", e ? MemHist_TimeOf(e) : 0);
    CHECK(MemHist_At(MH_LEN) == 0, "past the end");
    for (i = 1; i < MH_LEN; i++)
        CHECK(MemHist_TimeOf(MemHist_At(i)) == MemHist_TimeOf(MemHist_At(i - 1)) + 1, "order at %u", i);
    m = MemHist_Min(2);
    CHECK(m->bigMin == 0x100000 - 500 * 0x400 + 2 && m->bigMinT == 500, "bigMin 0x%X at %u", m->bigMin, m->bigMinT);
    CHECK(m->freeMin == 0x200000 - 999 * 0x100 + 2 && m->freeMinT == 999, "freeMin 0x%X at %u", m->freeMin, m->freeMinT);
    CHECK(m->nMax == 10 + 999 + 2 && m->nMaxT == 999, "nMax %u at %u", m->nMax, m->nMaxT);
    CHECK(m->ok == 998 && m->torn == 1 && m->capped == 1 && m->absent == 0, "states %u/%u/%u/%u",
          m->ok, m->torn, m->capped, m->absent);
    // the torn sample is in the ring with zeros and its state
    e = MemHist_At(900 - (1000 - MH_LEN));
    CHECK(e && ((e->st >> 4) & 3) == HW_TORN && e->v[2][1] == 0, "torn entry st=%02X", e ? e->st : 0);
    // KiB floor and saturation
    MemHist_Reset(0);
    fill(s, 0x2E00000, 0x5FB20, 70000, HW_OK);
    s[0].free = 0xFFFFFFFFu;
    MemHist_Push(1, s);
    e = MemHist_At(0);
    CHECK(e->v[0][0] == 0xFFFF && e->v[1][0] == (0x2E00001 >> 10) && e->v[2][1] == ((0x5FB20 + 2) >> 10)
          && e->v[3][2] == 0xFFFF, "units %u %u %u %u", e->v[0][0], e->v[1][0], e->v[2][1], e->v[3][2]);
    // 16-bit time wrap
    MemHist_Reset(0);
    for (t = 65500; t < 65600; t++) { fill(s, 100, 100, 1, HW_OK); MemHist_Push(t, s); }
    CHECK(MemHist_TimeOf(MemHist_At(0)) == 65500 && MemHist_TimeOf(MemHist_At(99)) == 65599, "wrap %u %u",
          MemHist_TimeOf(MemHist_At(0)), MemHist_TimeOf(MemHist_At(99)));
    // no complete sample yet: no minimum
    MemHist_Reset(0);
    fill(s, 1, 1, 1, HW_ABSENT);
    MemHist_Push(0, s);
    CHECK(MemHist_Min(0)->ok == 0 && MemHist_Min(0)->absent == 1 && MemHist_Min(0)->bigMin == 0xFFFFFFFFu, "absent min");
    // formatting never writes past its buffer
    for (t = 0; t < 400; t++) { fill(s, 0x1000 + t, 0x800, 3, HW_OK); MemHist_Push(t, s); }
    memset(canary, 0x5A, sizeof(canary));
    FmtInit(&f, canary, 64);
    MemHist_FormatTsv(&f, MH_LEN);
    MemHist_FormatMin(&f);
    CHECK(f.len < 64 && canary[63 + 1] == 0x5A && canary[sizeof(canary) - 1] == 0x5A, "Fmt overflow");
}

static u32 count_lines(const char *s) { u32 n = 0; while (*s) if (*s++ == '\n') n++; return n; }

// The four real heaps at their arena slots, sampled through g_hwHeaps like on the console.
static void test_sampler_and_crash(void)
{
    static Syn hm, h44, h10, hfb;
    static char buf[64 * 1024];
    Spec spm[] = { {0x1000, B_RAW, 0}, {0, B_FREE, 0} };
    Spec sp10[] = { {0x100000, B_MM, 0x766568}, {0x3000, B_FREE, 0}, {0x200, B_RAW, 0}, {0, B_FREE, 0} };
    Spec spfb[] = { {0x80, B_FREE, 0}, {0x80, B_RAW, 0}, {0, B_RAW, 0} };
    const MhEntry *e;
    const HwFree *c;
    Fmt f;
    u32 t;

    build(&hm,  HW_ARENA + g_hwHeaps[HWH_MAIN].off, 0x30000000u, 0x0200000, spm, 2);
    build(&h44, HW_ARENA + g_hwHeaps[HWH_H44M].off, 0x31000000u, 0x2C00000, spm, 2);   // the old size
    build(&h10, HW_ARENA + g_hwHeaps[HWH_H10M].off, 0x34000000u, 0x0B60000, sp10, 4);
    build(&hfb, HW_ARENA + g_hwHeaps[HWH_FBB].off,  0x35000000u, 0x0010000, spfb, 3);
    MemHist_Reset(3900000000000ull);
    for (t = 0; t < 5; t++) MemHist_Sample(t);
    NO_VIOLATION();
    e = MemHist_At(4);
    CHECK(e && e->st == 0, "states %02X", e ? e->st : 0xFF);
    CHECK(e && e->v[2][0] == (0x3000 + (0xB60000 - 0x100000 - 0x3000 - 0x200 - 4 * HW_HDR)) >> 10 && e->v[2][2] == 2,
          "h10m free %u KiB, %u blocks", e ? e->v[2][0] : 0, e ? e->v[2][2] : 0);
    CHECK(MemHist_Min(3)->last.free == 0x80 && MemHist_Min(3)->last.n == 1, "fbB %u", MemHist_Min(3)->last.free);
    // h10m in a size no build ever had: absent, the others still sampled
    wr(HW_ARENA + g_hwHeaps[HWH_H10M].off + 4, 0x0C60000);
    MemHist_Sample(5);
    e = MemHist_At(5);
    CHECK(((e->st >> 4) & 3) == HW_ABSENT && (e->st & 3) == HW_OK, "states %02X", e->st);
    wr(HW_ARENA + g_hwHeaps[HWH_H10M].off + 4, 0x0B60000);
    // the crash section: at-crash walks, lowest values, the last rows
    FmtInit(&f, buf, sizeof(buf));
    MemHist_CrashSection(&f, 3900000000000ull + 6000);
    c = MemHist_AtCrash();
    CHECK(c && c[2].st == HW_OK && c[2].n == 2, "at crash h10m st=%u n=%u", c ? c[2].st : 9, c ? c[2].n : 0);
    CHECK(strstr(buf, "at_crash h10m st=k") != 0, "crash section:\n%s", buf);
    CHECK(strstr(buf, "now_t=6 samples=6") != 0, "crash section time:\n%s", buf);
    CHECK(strstr(buf, "[memory_history]") != 0 && count_lines(strstr(buf, "[memory_history]")) == 1 + 2 + 6,
          "history rows:\n%s", buf);
    NO_VIOLATION();
    // the walk text and the block rows
    {
        static HwGroup store[16];
        HwGroups g;
        HwFull w;
        const HwHeapDef *d = &g_hwHeaps[HWH_H10M];
        HeapWalk_GroupInit(&g, store, 16);
        HeapWalk_Full(HW_ARENA + d->off, d->size, d->alt, 65536, HeapWalk_GroupFn, &g, &w);
        HeapWalk_GroupSort(&g);
        FmtInit(&f, buf, sizeof(buf));
        MemHist_FormatWalk(&f, "h10m", &w, &g, 64);
        CHECK(strstr(buf, "-> CONSISTENT") && strstr(buf, "0x00766568"), "walk text:\n%s", buf);
        FmtInit(&f, buf, sizeof(buf));
        HeapWalk_Full(HW_ARENA + d->off, d->size, d->alt, 65536, MemHist_BlockRow, &f, &w);
        CHECK(count_lines(buf) == 4 && strstr(buf, "used\tmemmgr\t0x00766568"), "block rows:\n%s", buf);
        NO_VIOLATION();
    }
}

int main(void)
{
    map_region(0x007F4000u, 0x2000);           // the arena page(s) around 0x7F4F20
    map_region(0x30000000u, 0x0200000);        // main
    map_region(0x31000000u, 0x2E00000);        // h44m
    map_region(0x34000000u, 0x0B60000);        // h10m
    map_region(0x35000000u, 0x0010000);        // fbB
    map_region(T_BASE, T_SIZE);                // test heap
    test_free_correct();
    test_free_torn();
    test_free_loop();
    test_free_cap();
    test_seen_cache();
    test_full();
    test_full_torn();
    test_full_small_blocks();
    test_ring();
    test_sampler_and_crash();
    printf("%u checks, %u failures\n", s_checks, s_failures);
    return s_failures ? 1 : 0;
}
