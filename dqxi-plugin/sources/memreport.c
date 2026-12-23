#include <3ds.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "memreport.h"
#include "common.h"
#include "fmt.h"
#include "fs_util.h"
#include "log_ring.h"
#include "overlay.h"

// See memreport.h. The sampler's cost is measured (system ticks, 268 MHz) and reported, so the
// console says what one second of history costs.

#define TICKS_PER_US    268u

static u32 s_costLastUs, s_costMaxUs;

void MemReport_Init(void)
{
    MemHist_Reset(osGetTime());
}

void MemReport_Tick(void)
{
    u64 t0 = svcGetSystemTick();
    u32 us;
    MemHist_Sample((u32)((osGetTime() - MemHist_StartMs()) / 1000u));
    us = (u32)((svcGetSystemTick() - t0) / TICKS_PER_US);
    s_costLastUs = us;
    if (us > s_costMaxUs) s_costMaxUs = us;
}

void MemReport_Collect(MemReport *m)
{
    const HwHeapDef *d = &g_hwHeaps[HWH_H10M];
    u64 t0 = osGetTime();
    u32 h;

    memset(m, 0, sizeof(*m));
    for (h = 0; h < MH_HEAPS; h++) HeapWalk_FreeDef(g_mhHeap[h], MH_MAX_NODES, 0, &m->now[h]);
    m->storage = (HwGroup *)malloc(MR_GROUPS_MAX * sizeof(HwGroup));
    HeapWalk_GroupInit(&m->groups, m->storage, m->storage ? MR_GROUPS_MAX : 0);
    HeapWalk_Full(HW_ARENA + d->off, d->size, d->alt, MR_FULL_MAX, HeapWalk_GroupFn, &m->groups, &m->walk);
    HeapWalk_GroupSort(&m->groups);
    m->walkMs = (u32)(osGetTime() - t0);
}

void MemReport_Free(MemReport *m)
{
    free(m->storage);
    m->storage = 0;
    HeapWalk_GroupInit(&m->groups, 0, 0);
}

// Formats into a malloc'd buffer with Fmt, then writes <dir>/<name>.
typedef void (*Writer)(Fmt *f, const void *arg);

static void write_file(const char *dir, const char *name, u32 cap, Writer fn, const void *arg)
{
    char path[160];
    char *buf = (char *)malloc(cap);
    Fmt f;

    if (!buf) { LogPushf(LK_INFO, "memory report: no memory for %s", name); return; }
    FmtInit(&f, buf, cap);
    fn(&f, arg);
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    FsuWrite(path, buf, f.len);
    free(buf);
}

typedef struct { const MemReport *m; bool crash; } TxtArg;

static void memory_txt(Fmt *f, const void *arg)
{
    const TxtArg *a = (const TxtArg *)arg;
    const HwFree *atCrash = MemHist_AtCrash();
    char human[20];

    FmtTimeHuman(osGetTime(), human);
    FmtStr(f, "DQXI-PLUGIN-MEMORY 1\nplugin=" PLUGIN_VERSION "\nreason=");
    FmtStr(f, a->crash ? "crash" : "manual");
    FmtStr(f, "\ntime="); FmtStr(f, human);
    FmtStr(f, "\nsampler: 1 sample a second, free lists of main/h44m/h10m/fbB, at most ");
    FmtDec(f, MH_MAX_NODES); FmtStr(f, " free blocks per heap; samples="); FmtDec(f, MemHist_Total());
    FmtStr(f, " kept="); FmtDec(f, MemHist_Count());
    FmtStr(f, " cost_us_last="); FmtDec(f, s_costLastUs);
    FmtStr(f, " cost_us_max="); FmtDec(f, s_costMaxUs);
    FmtStr(f, "\n\n[heaps_now] bytes; read while writing this report");
    FmtStr(f, a->crash ? " (game threads other than the faulting one may still run)\n" : " (game paused)\n");
    MemHist_FormatFree(f, "now", a->m->now);
    if (a->crash && atCrash) {
        FmtStr(f, "\n[heaps_at_crash] read by the exception handler\n");
        MemHist_FormatFree(f, "at_crash", atCrash);
    }
    FmtStr(f, "\n[heaps_lowest] since the plugin started (complete samples only)\n");
    MemHist_FormatMin(f);
    FmtStr(f, "\n");
    MemHist_FormatWalk(f, "h10m", &a->m->walk, a->m->storage ? &a->m->groups : 0, 64);
    FmtStr(f, "walk_ms="); FmtDec(f, a->m->walkMs);
    FmtStr(f, "\n\nfiles: mem_history.tsv (one row a second), h10m_blocks.tsv (every block of h10m)\n");
}

static void history_tsv(Fmt *f, const void *arg)
{
    (void)arg;
    MemHist_FormatTsv(f, MH_LEN);
}

static void blocks_tsv(Fmt *f, const void *arg)
{
    const HwHeapDef *d = &g_hwHeaps[HWH_H10M];
    HwFull w;
    (void)arg;
    FmtStr(f, "# h10m blocks in address order, read again for this file; kind: memmgr (vt = object vtable), raw (vt = first data word if it points into the game), free\n");
    FmtStr(f, "addr\tsize\tstate\tkind\tvt\n");
    HeapWalk_Full(HW_ARENA + d->off, d->size, d->alt, MR_FULL_MAX, MemHist_BlockRow, f, &w);
    FmtStr(f, "# state="); FmtChar(f, MemHist_StateChar(w.st));
    FmtStr(f, " blocks="); FmtDec(f, w.blocks);
    FmtStr(f, w.consistent ? " consistent\n" : " NOT consistent\n");
}

void MemReport_WriteFiles(const MemReport *m, const char *dir, bool crash)
{
    TxtArg a = { m, crash };
    // 48 bytes a block row; the heap may have grown a little since the walk.
    u32 rows = (m->walk.blocks < MR_FULL_MAX ? m->walk.blocks : MR_FULL_MAX) + 256;
    write_file(dir, "memory.txt", 24 * 1024, memory_txt, &a);
    write_file(dir, "mem_history.tsv", 512 + MH_LEN * 96, history_tsv, 0);
    write_file(dir, "h10m_blocks.tsv", 512 + rows * 48, blocks_tsv, 0);
}

// ---- report.json ------------------------------------------------------------------------------
static const char *st_json(u8 st)
{
    static const char *const k[] = { "ok", "absent", "torn", "capped" };
    return k[st & 3];
}

static void json_free(TextBuf *o, const char *key, const HwFree *s)
{
    u32 h;
    TextBuf_Printf(o, "\"%s\": [", key);
    for (h = 0; h < MH_HEAPS; h++)
        TextBuf_Printf(o, "%s{\"heap\": \"%s\", \"st\": \"%s\", \"free\": %lu, \"big\": %lu, \"blocks\": %lu}",
                       h ? ", " : "", g_hwHeaps[g_mhHeap[h]].name, st_json(s[h].st), s[h].free, s[h].big, s[h].n);
    TextBuf_Printf(o, "]");
}

void MemReport_Json(TextBuf *o, const MemReport *m, bool crash)
{
    const HwFree *atCrash = MemHist_AtCrash();
    const HwFull *w = &m->walk;
    const MhMin *mn;
    u32 h, i;

    TextBuf_Printf(o, "{\n    \"sampler\": {\"interval_s\": 1, \"samples\": %lu, \"kept\": %lu, \"max_nodes\": %u, "
                      "\"cost_us_last\": %lu, \"cost_us_max\": %lu},\n    ",
                   MemHist_Total(), MemHist_Count(), (unsigned)MH_MAX_NODES, s_costLastUs, s_costMaxUs);
    json_free(o, "now", m->now);
    if (crash && atCrash) { TextBuf_Printf(o, ",\n    "); json_free(o, "at_crash", atCrash); }
    TextBuf_Printf(o, ",\n    \"lowest\": [");
    for (h = 0; h < MH_HEAPS; h++) {
        mn = MemHist_Min(h);
        TextBuf_Printf(o, "%s\n      {\"heap\": \"%s\", \"ok\": %lu, \"torn\": %lu, \"capped\": %lu, \"absent\": %lu",
                       h ? "," : "", g_hwHeaps[g_mhHeap[h]].name, mn->ok, mn->torn, mn->capped, mn->absent);
        if (mn->ok)
            TextBuf_Printf(o, ", \"big\": %lu, \"big_t\": %lu, \"free\": %lu, \"free_t\": %lu, \"most_blocks\": %lu, \"most_blocks_t\": %lu",
                           mn->bigMin, mn->bigMinT, mn->freeMin, mn->freeMinT, mn->nMax, mn->nMaxT);
        TextBuf_Printf(o, "}");
    }
    TextBuf_Printf(o, "],\n    \"history_file\": \"mem_history.tsv\",\n");
    TextBuf_Printf(o, "    \"h10m_walk\": {\"st\": \"%s\", \"consistent\": %s, \"heap\": \"0x%08lX\", \"base\": \"0x%08lX\", "
                      "\"size\": %lu, \"blocks\": %lu, \"used_blocks\": %lu, \"used_bytes\": %lu, \"free_blocks\": %lu, "
                      "\"free_bytes\": %lu, \"biggest_free\": %lu, \"memmgr_blocks\": %lu, \"memmgr_bytes\": %lu, "
                      "\"raw_blocks\": %lu, \"raw_bytes\": %lu, \"sum_with_headers\": %lu, \"gaps\": %lu, "
                      "\"prev_mismatch\": %lu, \"walk_ms\": %lu, \"blocks_file\": \"h10m_blocks.tsv\",\n      \"by_vtable\": [",
                   st_json(w->st), w->consistent ? "true" : "false", w->desc, w->base, w->size, w->blocks,
                   w->usedBlocks, w->usedBytes, w->freeBlocks, w->freeBytes, w->bigFree, w->memmgrBlocks,
                   w->memmgrBytes, w->rawBlocks, w->rawBytes, w->sum, w->gaps, w->prevMismatch, m->walkMs);
    for (i = 0; i < m->groups.n && i < 32; i++)
        TextBuf_Printf(o, "%s\n        {\"vt\": \"0x%08lX\", \"kind\": \"%s\", \"blocks\": %lu, \"bytes\": %lu}",
                       i ? "," : "", m->groups.e[i].key, m->groups.e[i].kind == HWK_MEMMGR ? "memmgr" : "raw",
                       m->groups.e[i].count, m->groups.e[i].bytes);
    TextBuf_Printf(o, "]}\n  }");
}

// ---- menu page --------------------------------------------------------------------------------
void MemReport_K(char out[8], u32 bytes)
{
    if (bytes >= 10u * 1024u * 1024u) snprintf(out, 8, "%luM", (unsigned long)(bytes >> 20));
    else if (bytes >= 1024u * 1024u) snprintf(out, 8, "%lu.%luM", (unsigned long)(bytes >> 20),
                                              (unsigned long)(((bytes & 0xFFFFF) * 10) >> 20));
    else snprintf(out, 8, "%luK", (unsigned long)(bytes >> 10));
}

void MemReport_Show(void)
{
    static char lines[OVERLAY_MAX_LINES][49];
    const char *ptr[OVERLAY_MAX_LINES];
    char a[8], b[8], c[8], d[8];
    HwFree now[MH_HEAPS];
    const MhMin *mn;
    u32 h, n = 0;

    for (h = 0; h < MH_HEAPS; h++) HeapWalk_FreeDef(g_mhHeap[h], MH_MAX_NODES, 0, &now[h]);
    snprintf(lines[n++], 49, "heap  free/biggest now   lowest free/big");
    for (h = 0; h < MH_HEAPS; h++) {
        mn = MemHist_Min(h);
        if (now[h].st != HW_OK) {
            snprintf(lines[n++], 49, "%-5s %s", g_hwHeaps[g_mhHeap[h]].name,
                     now[h].st == HW_ABSENT ? "absent" : now[h].st == HW_TORN ? "busy" : "too many blocks");
            continue;
        }
        MemReport_K(a, now[h].free); MemReport_K(b, now[h].big);
        if (mn->ok) { MemReport_K(c, mn->freeMin); MemReport_K(d, mn->bigMin); }
        else { strcpy(c, "-"); strcpy(d, "-"); }
        snprintf(lines[n++], 49, "%-5s %6s/%-6s low %6s/%s", g_hwHeaps[g_mhHeap[h]].name, a, b, c, d);
    }
    snprintf(lines[n++], 49, "%lu samples (1/s), last %lu kept", MemHist_Total(), MemHist_Count());
    snprintf(lines[n++], 49, "cost per sample: %lu us, max %lu us", s_costLastUs, s_costMaxUs);
    snprintf(lines[n++], 49, "RAM only: saved with crash and bug reports");
    for (h = 0; h < n; h++) ptr[h] = lines[h];
    Overlay_Lines("Memory (free / biggest block)", ptr, (int)n);
}
