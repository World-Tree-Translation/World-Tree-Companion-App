#ifndef DQXI_PLUGIN_HOST
#include <3ds.h>
#endif
#include <string.h>
#include "memhist.h"

// See memhist.h. All state is static: 8176 bytes of ring, a few hundred of minimums.

const u8 g_mhHeap[MH_HEAPS] = { HWH_MAIN, HWH_H44M, HWH_H10M, HWH_FBB };

static MhEntry s_ring[MH_LEN];
static u32     s_head;              // next slot written
static u32     s_count;             // valid entries
static u32     s_total;             // samples since the start
static u32     s_lastT;             // full t of the newest entry
static u64     s_startMs;
static MhMin   s_min[MH_HEAPS];
static HwSeen  s_seen[MH_HEAPS];    // the sampler's proved bounds (never used by the handler)
static HwFree  s_atCrash[MH_HEAPS];
static bool    s_haveCrash;

static u16 sat16(u32 v) { return v > 0xFFFFu ? 0xFFFFu : (u16)v; }

void MemHist_Reset(u64 startMs)
{
    u32 h;
    memset(s_ring, 0, sizeof(s_ring));
    memset(s_seen, 0, sizeof(s_seen));
    memset(s_min, 0, sizeof(s_min));
    for (h = 0; h < MH_HEAPS; h++) { s_min[h].bigMin = 0xFFFFFFFFu; s_min[h].freeMin = 0xFFFFFFFFu; }
    s_head = s_count = s_total = s_lastT = 0;
    s_startMs = startMs;
    s_haveCrash = false;
}

void MemHist_Push(u32 t, const HwFree s[MH_HEAPS])
{
    MhEntry *e = &s_ring[s_head];
    MhMin *m;
    u32 h;

    e->t = (u16)t;
    e->st = 0;
    e->rsv = 0;
    for (h = 0; h < MH_HEAPS; h++) {
        m = &s_min[h];
        m->last = s[h];
        e->st |= (u8)((s[h].st & 3) << (2 * h));
        if (s[h].st != HW_OK) {
            e->v[h][0] = e->v[h][1] = e->v[h][2] = 0;
            if (s[h].st == HW_TORN) m->torn++;
            else if (s[h].st == HW_CAPPED) m->capped++;
            else m->absent++;
            continue;
        }
        e->v[h][0] = sat16(s[h].free >> 10);
        e->v[h][1] = sat16(s[h].big >> 10);
        e->v[h][2] = sat16(s[h].n);
        m->ok++;
        if (s[h].big < m->bigMin) { m->bigMin = s[h].big; m->bigMinT = t; }
        if (s[h].free < m->freeMin) { m->freeMin = s[h].free; m->freeMinT = t; }
        if (s[h].n > m->nMax) { m->nMax = s[h].n; m->nMaxT = t; }
    }
    s_lastT = t;
    s_head = (s_head + 1) % MH_LEN;
    if (s_count < MH_LEN) s_count++;
    s_total++;
}

void MemHist_Sample(u32 t)
{
    HwFree s[MH_HEAPS];
    u32 h;
    for (h = 0; h < MH_HEAPS; h++) HeapWalk_FreeDef(g_mhHeap[h], MH_MAX_NODES, &s_seen[h], &s[h]);
    MemHist_Push(t, s);
}

u32 MemHist_Count(void)  { return s_count; }
u32 MemHist_Total(void)  { return s_total; }
u64 MemHist_StartMs(void) { return s_startMs; }
const MhMin *MemHist_Min(u32 h) { return h < MH_HEAPS ? &s_min[h] : 0; }

const MhEntry *MemHist_At(u32 i)
{
    if (i >= s_count) return 0;
    return &s_ring[(s_head + MH_LEN - s_count + i) % MH_LEN];
}

// The ring spans minutes, so the 16-bit time is unambiguous next to the newest full one.
u32 MemHist_TimeOf(const MhEntry *e)
{
    return s_lastT - (u16)((u16)s_lastT - e->t);
}

// ---- text -------------------------------------------------------------------------------------
char MemHist_StateChar(u8 st)
{
    static const char k[] = { 'k', '-', 'T', 'C' };
    return k[st & 3];
}

static const char *heap_name(u32 h) { return g_hwHeaps[g_mhHeap[h]].name; }

static void tab(Fmt *f) { FmtChar(f, '\t'); }

static void key_dec(Fmt *f, const char *key, u32 v)
{
    FmtChar(f, ' '); FmtStr(f, key); FmtChar(f, '='); FmtDec(f, v);
}

static void when(Fmt *f, u32 t)
{
    char human[20];
    FmtStr(f, " (t="); FmtDec(f, t); FmtStr(f, "s ");
    FmtTimeHuman(s_startMs + (u64)t * 1000u, human);
    FmtStr(f, human); FmtChar(f, ')');
}

void MemHist_FormatTsv(Fmt *f, u32 rows)
{
    char human[20];
    u32 h, i, from;
    const MhEntry *e;

    FmtTimeHuman(s_startMs, human);
    FmtStr(f, "# DQXI plugin memory history: 1 sample a second, oldest first; plugin start ");
    FmtStr(f, human);
    FmtStr(f, "; free/big in KiB (floor), blocks = free blocks; st: k ok, - absent, T torn, C capped\n");
    FmtStr(f, "t_s");
    for (h = 0; h < MH_HEAPS; h++) {
        tab(f); FmtStr(f, heap_name(h)); FmtStr(f, "_st");
        tab(f); FmtStr(f, heap_name(h)); FmtStr(f, "_free_k");
        tab(f); FmtStr(f, heap_name(h)); FmtStr(f, "_big_k");
        tab(f); FmtStr(f, heap_name(h)); FmtStr(f, "_blocks");
    }
    FmtLine(f);
    from = (rows < s_count) ? s_count - rows : 0;
    for (i = from; i < s_count; i++) {
        e = MemHist_At(i);
        FmtDec(f, MemHist_TimeOf(e));
        for (h = 0; h < MH_HEAPS; h++) {
            tab(f); FmtChar(f, MemHist_StateChar((u8)(e->st >> (2 * h))));
            tab(f); FmtDec(f, e->v[h][0]);
            tab(f); FmtDec(f, e->v[h][1]);
            tab(f); FmtDec(f, e->v[h][2]);
        }
        FmtLine(f);
    }
}

void MemHist_FormatMin(Fmt *f)
{
    const MhMin *m;
    u32 h;

    for (h = 0; h < MH_HEAPS; h++) {
        m = &s_min[h];
        FmtStr(f, heap_name(h));
        if (m->ok) {
            key_dec(f, "lowest_big", m->bigMin); when(f, m->bigMinT);
            key_dec(f, "lowest_free", m->freeMin); when(f, m->freeMinT);
            key_dec(f, "most_free_blocks", m->nMax); when(f, m->nMaxT);
        } else {
            FmtStr(f, " no complete sample");
        }
        key_dec(f, "ok", m->ok); key_dec(f, "torn", m->torn);
        key_dec(f, "capped", m->capped); key_dec(f, "absent", m->absent);
        FmtLine(f);
    }
}

void MemHist_FormatFree(Fmt *f, const char *label, const HwFree s[MH_HEAPS])
{
    u32 h;
    for (h = 0; h < MH_HEAPS; h++) {
        FmtStr(f, label); FmtChar(f, ' '); FmtStr(f, heap_name(h));
        FmtStr(f, " st="); FmtChar(f, MemHist_StateChar(s[h].st));
        key_dec(f, "free", s[h].free); key_dec(f, "big", s[h].big); key_dec(f, "blocks", s[h].n);
        FmtLine(f);
    }
}

void MemHist_CrashSection(Fmt *f, u64 nowMs)
{
    u32 h, t = (u32)((nowMs - s_startMs) / 1000u);

    for (h = 0; h < MH_HEAPS; h++) HeapWalk_FreeDef(g_mhHeap[h], MH_MAX_NODES, 0, &s_atCrash[h]);
    s_haveCrash = true;
    FmtStr(f, "[memory] free bytes / biggest free block / free blocks; t = seconds since the plugin started\n");
    FmtStr(f, "now_t="); FmtDec(f, t); key_dec(f, "samples", s_total); FmtLine(f);
    MemHist_FormatFree(f, "at_crash", s_atCrash);
    FmtStr(f, "[memory_lowest] since the plugin started (complete samples only)\n");
    MemHist_FormatMin(f);
    FmtStr(f, "[memory_history] last samples\n");
    MemHist_FormatTsv(f, MH_CRASH_ROWS);
}

const HwFree *MemHist_AtCrash(void)
{
    return s_haveCrash ? s_atCrash : 0;
}

static const char *kind_name(u8 k)
{
    return k == HWK_FREE ? "free" : k == HWK_MEMMGR ? "memmgr" : "raw";
}

static void block_line(Fmt *f, const HwBlock *b)
{
    FmtStr(f, "  0x"); FmtHex32(f, b->size); FmtStr(f, " @0x"); FmtHex32(f, b->addr);
    if (b->kind != HWK_FREE) {
        FmtChar(f, ' '); FmtStr(f, kind_name(b->kind));
        if (b->key) { FmtStr(f, " vt=0x"); FmtHex32(f, b->key); }
    }
    FmtLine(f);
}

static const char *st_name(u8 st)
{
    static const char *const k[] = { "ok", "absent", "torn", "capped" };
    return k[st & 3];
}

void MemHist_FormatWalk(Fmt *f, const char *name, const HwFull *w, const HwGroups *g, u32 maxGroups)
{
    u32 i;

    FmtStr(f, "["); FmtStr(f, name); FmtStr(f, "_walk] every block in address order\n");
    FmtStr(f, "state="); FmtStr(f, st_name(w->st));
    FmtStr(f, " heap=0x"); FmtHex32(f, w->desc);
    FmtStr(f, " base=0x"); FmtHex32(f, w->base);
    FmtStr(f, " size=0x"); FmtHex32(f, w->size);
    if (w->st == HW_TORN || w->st == HW_CAPPED) { FmtStr(f, " stopped_at=0x"); FmtHex32(f, w->tornAt); }
    FmtLine(f);
    if (w->st == HW_ABSENT) return;
    FmtStr(f, "blocks="); FmtDec(f, w->blocks);
    key_dec(f, "used", w->usedBlocks); key_dec(f, "used_bytes", w->usedBytes);
    key_dec(f, "free", w->freeBlocks); key_dec(f, "free_bytes", w->freeBytes);
    key_dec(f, "biggest_free", w->bigFree); FmtLine(f);
    FmtStr(f, "memmgr="); FmtDec(f, w->memmgrBlocks); key_dec(f, "memmgr_bytes", w->memmgrBytes);
    key_dec(f, "raw", w->rawBlocks); key_dec(f, "raw_bytes", w->rawBytes); FmtLine(f);
    FmtStr(f, "check: sum(0x1C + size)=0x"); FmtHex32(f, w->sum);
    FmtStr(f, w->sum == w->size ? " == " : " != "); FmtStr(f, "size 0x"); FmtHex32(f, w->size);
    key_dec(f, "headers", w->blocks * HW_HDR);
    key_dec(f, "gaps", w->gaps); key_dec(f, "prev_mismatch", w->prevMismatch);
    FmtStr(f, w->consistent ? " -> CONSISTENT\n" : " -> NOT CONSISTENT\n");
    FmtStr(f, "biggest free blocks:\n");
    for (i = 0; i < HW_TOP_FREE && w->topFree[i].size; i++) block_line(f, &w->topFree[i]);
    FmtStr(f, "biggest used blocks:\n");
    for (i = 0; i < HW_TOP_USED && w->topUsed[i].size; i++) block_line(f, &w->topUsed[i]);
    if (!g) return;
    FmtStr(f, "used by vtable (memmgr: object vtable; raw: first data word; vt=- none), biggest first:\n");
    FmtStr(f, "  bytes\tblocks\tkind\tvt\n");
    for (i = 0; i < g->n && i < maxGroups; i++) {
        FmtStr(f, "  "); FmtDec(f, g->e[i].bytes); tab(f); FmtDec(f, g->e[i].count); tab(f);
        FmtStr(f, kind_name(g->e[i].kind)); tab(f);
        if (g->e[i].key) { FmtStr(f, "0x"); FmtHex32(f, g->e[i].key); } else FmtChar(f, '-');
        FmtLine(f);
    }
    if (g->n > maxGroups || g->otherCount) {
        u32 c = g->otherCount, b = g->otherBytes;
        for (i = maxGroups; i < g->n; i++) { c += g->e[i].count; b += g->e[i].bytes; }
        FmtStr(f, "  "); FmtDec(f, b); tab(f); FmtDec(f, c); FmtStr(f, "\tother\t-\n");
    }
}

void MemHist_BlockRow(void *ctx, const HwBlock *b)
{
    Fmt *f = (Fmt *)ctx;
    FmtStr(f, "0x"); FmtHex32(f, b->addr); tab(f);
    FmtDec(f, b->size); tab(f);
    FmtStr(f, b->kind == HWK_FREE ? "free" : "used"); tab(f);
    FmtStr(f, kind_name(b->kind)); tab(f);
    if (b->key) { FmtStr(f, "0x"); FmtHex32(f, b->key); } else FmtChar(f, '-');
    FmtLine(f);
}
