#ifdef DQXI_MEMWATCH

#include <3ds.h>
#include <malloc.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "memwatch.h"
#include "common.h"
#include "fmt.h"
#include "fs_util.h"
#include "log_ring.h"
#include "overlay.h"

// See memwatch.h for what is read and why. Offsets: UIMem_BuildArena (FUN_00102ef8), Ghidra
// 2026-10-30; block pools and fall-back heaps: dqxi-notes/re/GLYPH_BUDGET_RE.md (proved live).

#define ARENA           0x007F4F20u
#define SAMPLE_TICKS    25u                 // 25 x 20 ms = 2 samples a second
#define FLUSH_SAMPLES   10u                 // append to the card every 5 s
#define FILE_MAX        (8u * 1024u * 1024u)
#define WALK_MAX        40000u              // free blocks followed per heap and per sample
#define LINE_BUF        (16u * 1024u)

#define RD(a)           (*(volatile u32 *)(a))

// ---- definitions ------------------------------------------------------------------------------
typedef struct { const char *name; u32 off; u32 size; } HeapDef;   // size 0: set by the game

static const HeapDef kHeaps[] = {
    { "main",  0x00C, 0x0200000 },
    { "h44m",  0x0CC, 0x2E00000 },   // 0x2C00000 + 2 Mo (kit HEAP44_GROW, issue #23)
    { "h10m",  0x03C, 0x0A60000 },
    { "h3m",   0x0FC, 0x0300000 },
    { "h1m75", 0x12C, 0x01C0000 },
    { "h256k", 0x06C, 0x0040000 },
    { "h160k", 0x09C, 0x0028000 },
    { "fbA",   0x1A8, 0 },                  // fall-back heap of block pool A
    { "fbB",   0x224, 0 },                  // fall-back heap of block pool B (bug #12)
};
#define N_HEAPS (sizeof(kHeaps) / sizeof(kHeaps[0]))

typedef struct { const char *name; u32 off; u32 sizes[5]; } PoolDef;
static const PoolDef kPools[] = {
    { "A", 0x154, { 0x10, 0x20, 0x30, 0x40, 0x50 } },
    { "B", 0x1D0, { 0x10, 0x20, 0x40, 0x84, 0xC0 } },
};

typedef struct { const char *name; u32 off; } VramDef;
static const VramDef kVramLists[] = { { "vA", 0x254 }, { "vB1", 0x284 }, { "vB2", 0x304 } };
static const VramDef kVramSlots[] = { { "sB1", 0x2B4 }, { "sB2", 0x2DC } };
#define N_VLISTS 3
#define N_VSLOTS 2

// ---- one sample -------------------------------------------------------------------------------
enum { ST_OK = 0, ST_ABSENT, ST_TORN };     // absent: arena not built yet; torn: changed under us

typedef struct { u32 free, big, n; u8 st; } HeapStat;
typedef struct { u32 freeBlocks[5]; u8 st; } PoolStat;
typedef struct { u32 sum, big, nodes, spare; u8 st; } ListStat;
typedef struct { u32 freeSlots, size, count, word9; u8 st; } SlotStat;

typedef struct {
    u32      t;                             // seconds since the plugin started
    u32      appUsed, appAnnounced, appRegion;
    u32      plgUsed, plgArena;
    HeapStat heap[N_HEAPS];
    PoolStat pool[2];
    ListStat vlist[N_VLISTS];
    SlotStat vslot[N_VSLOTS];
} Sample;

static Sample  s_now, s_low;               // s_low: lowest free / biggest seen (menu page)
static bool    s_haveLow;
static char    s_path[96];
static char    s_buf[LINE_BUF];
static u32     s_len, s_samples, s_written;
static bool    s_open, s_full;
static u64     s_start;

// ---- safe reads -------------------------------------------------------------------------------
// A node of the VRAM allocators lives wherever the game's arena allocator put it: ask the kernel
// whether its page is mapped and readable before touching it (one query per page, cached).
static u32 s_okLo, s_okHi;

static bool Readable(u32 addr, u32 len)
{
    MemInfo mi;
    PageInfo pi;
    if ((addr & 3) || addr + len < addr) return false;
    if (addr >= s_okLo && addr + len <= s_okHi) return true;
    if (R_FAILED(svcQueryMemory(&mi, &pi, addr))) return false;
    if (mi.state == MEMSTATE_FREE || !(mi.perm & MEMPERM_READ)) return false;
    if (addr + len > mi.base_addr + mi.size) return false;
    s_okLo = mi.base_addr;
    s_okHi = mi.base_addr + mi.size;
    return true;
}

// Free-list heap (FUN_0010e5d8): +0x04 size, +0x0C header size 0x1C, +0x10 start, sentinel block at
// +0x14 whose next-free (+0x0C) is +0x20. Block: {prev, next, prevFree, nextFree, size|flag}.
static void WalkHeap(const HeapDef *d, HeapStat *s)
{
    u32 desc = ARENA + d->off;
    u32 size, base, sentinel, cur, sz, n = 0;

    memset(s, 0, sizeof(*s));
    size = RD(desc + 4);
    base = RD(desc + 0x10);
    if (RD(desc + 0x0C) != 0x1C || (d->size && size != d->size) || !size || !Readable(base, 4)) {
        s->st = ST_ABSENT;
        return;
    }
    sentinel = desc + 0x14;
    cur = RD(desc + 0x20);
    while (cur != sentinel) {
        if (n >= WALK_MAX || cur < base || cur + 0x14 > base + size || (cur & 3)) {
            s->st = ST_TORN;
            return;
        }
        sz = RD(cur + 0x10) & 0x7FFFFFFF;
        if (sz > size) { s->st = ST_TORN; return; }
        s->free += sz;
        if (sz > s->big) s->big = sz;
        n++;
        cur = RD(cur + 0x0C);
    }
    s->n = n;
}

// Block pool: 5 classes {freeHead, base, blockSize, count} from +4 (GLYPH_BUDGET_RE.md section 1).
static void WalkPool(const PoolDef *d, PoolStat *s)
{
    u32 i, e, head, base, bs, cnt, end, n;

    memset(s, 0, sizeof(*s));
    for (i = 0; i < 5; i++) {
        e = ARENA + d->off + 4 + i * 0x10;
        head = RD(e); base = RD(e + 4); bs = RD(e + 8); cnt = RD(e + 0x0C);
        if (bs != d->sizes[i] || !cnt) { s->st = ST_ABSENT; return; }
        end = base + cnt * bs;
        n = 0;
        while (head) {
            if (n > cnt || head < base || head >= end || ((head - base) % bs)) { s->st = ST_TORN; return; }
            n++;
            head = RD(head);
        }
        s->freeBlocks[i] = n;
    }
}

// List allocator (FUN_001082ac): node {next, prev, start, end}; list sentinels at +0x10 and +0x20.
static u32 WalkNodes(u32 sentinel, u32 *sum, u32 *big, bool *torn)
{
    u32 cur = RD(sentinel), n = 0, a, b;
    while (cur != sentinel) {
        if (n >= 4096 || !Readable(cur, 16)) { *torn = true; return n; }
        if (sum) {
            a = RD(cur + 8); b = RD(cur + 0x0C);
            if (b < a) { *torn = true; return n; }
            *sum += b - a;
            if (b - a > *big) *big = b - a;
        }
        n++;
        cur = RD(cur);
    }
    return n;
}

static void WalkVramList(const VramDef *d, ListStat *s)
{
    u32 desc = ARENA + d->off;
    bool torn = false;
    memset(s, 0, sizeof(*s));
    if (!RD(desc + 0x10)) { s->st = ST_ABSENT; return; }
    s->nodes = WalkNodes(desc + 0x10, &s->sum, &s->big, &torn);
    if (!torn) s->spare = WalkNodes(desc + 0x20, 0, 0, &torn);
    s->st = torn ? ST_TORN : ST_OK;
}

// Slot allocator (FUN_00108510): node {next, prev, addr} on the list at +0x10; +0x1C slot size,
// +0x20 slot count, +0x24 a counter set to 0 at build time (logged raw).
static void WalkVramSlots(const VramDef *d, SlotStat *s)
{
    u32 desc = ARENA + d->off, sentinel = desc + 0x10, cur, n = 0;
    memset(s, 0, sizeof(*s));
    s->size = RD(desc + 0x1C); s->count = RD(desc + 0x20); s->word9 = RD(desc + 0x24);
    if (!s->count || s->count > 64) { s->st = ST_ABSENT; return; }
    cur = RD(sentinel);
    while (cur != sentinel) {
        if (n > s->count || !Readable(cur, 12)) { s->st = ST_TORN; return; }
        n++;
        cur = RD(cur);
    }
    s->freeSlots = n;
}

static void TakeSample(Sample *x)
{
    s64 v = 0;
    struct mallinfo mi = mallinfo();
    u32 i;

    x->t = (u32)((osGetTime() - s_start) / 1000);
    svcGetSystemInfo(&v, 0, 1);         x->appUsed = (u32)v;          // APPLICATION region used
    x->appAnnounced = RD(0x1FF80040);                                  // APPMEMALLOC (Luma lowers it)
    v = 0; svcGetSystemInfo(&v, 0x10000, 0x80); x->appRegion = (u32)v; // Luma: region size
    x->plgUsed = (u32)mi.uordblks;
    x->plgArena = (u32)mi.arena;                                      // high-water: trimming is off
    for (i = 0; i < N_HEAPS; i++) WalkHeap(&kHeaps[i], &x->heap[i]);
    for (i = 0; i < 2; i++) WalkPool(&kPools[i], &x->pool[i]);
    for (i = 0; i < N_VLISTS; i++) WalkVramList(&kVramLists[i], &x->vlist[i]);
    for (i = 0; i < N_VSLOTS; i++) WalkVramSlots(&kVramSlots[i], &x->vslot[i]);
}

#define LOWER(field) do { if (x->field < s_low.field) s_low.field = x->field; } while (0)
static void KeepLowest(const Sample *x)
{
    u32 i;
    if (!s_haveLow) { s_low = *x; s_haveLow = true; return; }
    if (x->plgArena > s_low.plgArena) s_low.plgArena = x->plgArena;
    for (i = 0; i < N_HEAPS; i++)
        if (x->heap[i].st == ST_OK) { LOWER(heap[i].free); LOWER(heap[i].big); }
    for (i = 0; i < N_VLISTS; i++)
        if (x->vlist[i].st == ST_OK) { LOWER(vlist[i].sum); LOWER(vlist[i].big); }
    for (i = 0; i < 2; i++)
        if (x->pool[i].st == ST_OK) { u32 c; for (c = 0; c < 5; c++) LOWER(pool[i].freeBlocks[c]); }
}

// ---- TSV --------------------------------------------------------------------------------------
static void Put(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void Put(const char *fmt, ...)
{
    va_list ap;
    int n;
    if (s_len >= LINE_BUF - 1) return;
    va_start(ap, fmt);
    n = vsnprintf(s_buf + s_len, LINE_BUF - s_len, fmt, ap);
    va_end(ap);
    if (n > 0) s_len = (s_len + (u32)n < LINE_BUF) ? s_len + (u32)n : LINE_BUF - 1;
}

static const char kSt[] = { 'k', '-', 'T' };   // ok / absent / torn

static void Header(void)
{
    u32 i, c;
    Put("t_s\tapp_used\tapp_announced\tapp_region\tplg_used\tplg_arena");
    for (i = 0; i < N_HEAPS; i++)
        Put("\t%s_st\t%s_free\t%s_big\t%s_blocks", kHeaps[i].name, kHeaps[i].name, kHeaps[i].name, kHeaps[i].name);
    for (i = 0; i < 2; i++) {
        Put("\tpool%s_st", kPools[i].name);
        for (c = 0; c < 5; c++) Put("\tpool%s_free%u", kPools[i].name, (unsigned)kPools[i].sizes[c]);
    }
    for (i = 0; i < N_VLISTS; i++)
        Put("\t%s_st\t%s_list10_sum\t%s_list10_big\t%s_list10_nodes\t%s_list20_nodes",
            kVramLists[i].name, kVramLists[i].name, kVramLists[i].name, kVramLists[i].name, kVramLists[i].name);
    for (i = 0; i < N_VSLOTS; i++)
        Put("\t%s_st\t%s_free\t%s_count\t%s_size\t%s_word24",
            kVramSlots[i].name, kVramSlots[i].name, kVramSlots[i].name, kVramSlots[i].name, kVramSlots[i].name);
    Put("\n");
}

static void Row(const Sample *x)
{
    u32 i, c;
    Put("%lu\t%lu\t%lu\t%lu\t%lu\t%lu", (unsigned long)x->t, (unsigned long)x->appUsed,
        (unsigned long)x->appAnnounced, (unsigned long)x->appRegion, (unsigned long)x->plgUsed,
        (unsigned long)x->plgArena);
    for (i = 0; i < N_HEAPS; i++)
        Put("\t%c\t%lu\t%lu\t%lu", kSt[x->heap[i].st], (unsigned long)x->heap[i].free,
            (unsigned long)x->heap[i].big, (unsigned long)x->heap[i].n);
    for (i = 0; i < 2; i++) {
        Put("\t%c", kSt[x->pool[i].st]);
        for (c = 0; c < 5; c++) Put("\t%lu", (unsigned long)x->pool[i].freeBlocks[c]);
    }
    for (i = 0; i < N_VLISTS; i++)
        Put("\t%c\t%lu\t%lu\t%lu\t%lu", kSt[x->vlist[i].st], (unsigned long)x->vlist[i].sum,
            (unsigned long)x->vlist[i].big, (unsigned long)x->vlist[i].nodes, (unsigned long)x->vlist[i].spare);
    for (i = 0; i < N_VSLOTS; i++)
        Put("\t%c\t%lu\t%lu\t%lx\t%lu", kSt[x->vslot[i].st], (unsigned long)x->vslot[i].freeSlots,
            (unsigned long)x->vslot[i].count, (unsigned long)x->vslot[i].size, (unsigned long)x->vslot[i].word9);
    Put("\n");
}

// ---- public -----------------------------------------------------------------------------------
void MemWatch_Init(void)
{
    char stamp[16];
    s_start = osGetTime();
    mallopt(M_TRIM_THRESHOLD, 0x7FFFFFFF);  // the heap never shrinks: mallinfo().arena = peak
    FmtTimeStamp(s_start, stamp);
    snprintf(s_path, sizeof(s_path), PLUGIN_DIR "/mem_%s.tsv", stamp);
    s_open = true;
    Header();
    MemWatch_Flush();
    LogPushf(LK_INFO, "memwatch: %s", s_path);
}

void MemWatch_Flush(void)
{
    u64 size = 0;
    if (!s_open || !s_len) return;
    if (!s_full && R_SUCCEEDED(FsuAppend(s_path, s_buf, s_len, &size))) {
        s_written = (u32)size;
        if (s_written >= FILE_MAX) {
            s_full = true;
            LogPush(LK_INFO, "memwatch: file full (8 MB), sampling for the menu only");
        }
    }
    s_len = 0;
}

void MemWatch_Tick(u32 ticks)
{
    if (!s_open || (ticks % SAMPLE_TICKS)) return;
    TakeSample(&s_now);
    KeepLowest(&s_now);
    if (!s_full) Row(&s_now);
    if (++s_samples % FLUSH_SAMPLES == 0 || s_len > LINE_BUF - 2048) MemWatch_Flush();
}

static void K(char *out, u32 bytes)        // "12.3M" / "456K"
{
    if (bytes >= 10u * 1024u * 1024u) snprintf(out, 8, "%luM", (unsigned long)(bytes >> 20));
    else if (bytes >= 1024u * 1024u) snprintf(out, 8, "%lu.%luM", (unsigned long)(bytes >> 20),
                                              (unsigned long)(((bytes & 0xFFFFF) * 10) >> 20));
    else snprintf(out, 8, "%luK", (unsigned long)(bytes >> 10));
}

static void HeapLine(char *out, const char *name, const HeapStat *now, const HeapStat *low)
{
    char a[8], b[8], c[8], d[8];
    if (now->st != ST_OK) { snprintf(out, 49, "%-5s %s", name, now->st == ST_TORN ? "busy" : "absent"); return; }
    K(a, now->free); K(b, now->big); K(c, low->free); K(d, low->big);
    snprintf(out, 49, "%-5s %6s/%-6s low %6s/%s", name, a, b, c, d);
}

void MemWatch_Show(void)
{
    static char lines[OVERLAY_MAX_LINES][49];
    const char *ptr[OVERLAY_MAX_LINES];
    char a[8], b[8], c[8];
    Sample x;
    u32 i, n = 0;
    static const u8 shown[] = { 0, 1, 2, 3, 8 };   // main, h44m, h10m, h3m, fbB

    TakeSample(&x);                          // the game is paused: a calm read
    KeepLowest(&x);
    K(a, x.appUsed); K(b, x.appAnnounced); K(c, x.plgArena);
    snprintf(lines[n++], 49, "App %s used / %s given, plugin %s", a, b, c);
    snprintf(lines[n++], 49, "heap  free/biggest now   lowest seen");
    for (i = 0; i < sizeof(shown); i++)
        HeapLine(lines[n++], kHeaps[shown[i]].name, &x.heap[shown[i]], &s_low.heap[shown[i]]);
    for (i = 0; i < N_VLISTS && n < OVERLAY_MAX_LINES; i += 2) {   // vA, vB2
        ListStat *v = &x.vlist[i];
        char d[8], e[8];
        if (v->st != ST_OK) { snprintf(lines[n++], 49, "%-5s busy", kVramLists[i].name); continue; }
        K(a, v->sum); K(b, v->big); K(d, s_low.vlist[i].sum); K(e, s_low.vlist[i].big);
        snprintf(lines[n++], 49, "%-5s %6s/%-6s low %6s/%s", kVramLists[i].name, a, b, d, e);
    }
    for (i = 0; i < n; i++) ptr[i] = lines[i];
    Overlay_Lines("Memory (free / biggest block)", ptr, (int)n);
    MemWatch_Flush();
}

#endif
