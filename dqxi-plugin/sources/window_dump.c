#include <3ds.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "window_dump.h"
#include "build_fp.h"
#include "build_tag.h"
#include "common.h"
#include "fmt.h"
#include "fs_util.h"
#include "log_ring.h"
#include "memscan.h"
#include "pane_geom.h"
#include "utf16.h"
#include "overlay.h"
#include "report_crash.h"
#include "screen_grab.h"
#include "session_journal.h"
#include "json_out.h"
#include "textbuf.h"
#include "memreport.h"

#define MGR_GLOBAL       0x006F1F7Cu   // tap kMgrDat (Game_GetContext singleton), base 0
#define MGR_VARIANT_OFF  0x39Cu        // tap kMgrVariantOff
#define MGR_GROUP_OFF    0x3A0u
#define PACK_LOADER      0x003882F0u   // tap packload: code base check
#define PACK_LOADER_SIG  0xE92D40F8u
#define RAW_LAYOUTS_MAX  64
#define PAGES_MAX        8
#define TEXT_UNITS_MAX   400

static u32 rd(u32 addr)
{
    u32 v = 0;
    return MemScan_Read32(addr, &v) ? v : 0;
}

// ---- message manager (tap ReadMgr) ------------------------------------------------------------
static u32 read_mgr(void)
{
    u32 ctx = rd(MGR_GLOBAL), p1, p2;
    if (!ctx) return 0;
    p1 = rd(ctx);
    if (!p1) return 0;
    p2 = rd(p1 + 8);
    if (!p2) return 0;
    return rd(p2 + 0x6C);
}

static void utf16_out(TextBuf *o, u32 ptr)
{
    char buf[TEXT_UNITS_MAX * 4];
    Utf16_Decode(ptr, TEXT_UNITS_MAX, buf, sizeof(buf));
    TextBuf_Printf(o, "%s", buf);
}

// Pages of the active message group: variant+4 -> group array -> record[gpos] -> pages (0x1C),
// text at page+0x14 (self-relative offsets, devoutils/LUMA_PLUGIN_HOOKS.md). Best effort.
static void write_message_pages(TextBuf *o, u32 mgr, u32 var)
{
    u32 grel, group, gpos, ng, rrel, rec, cnt, prel, pages, i, page, trel;
    grel = rd(var + 4);
    if (!grel) { TextBuf_Printf(o, "  (no group array)\n"); return; }
    group = var + 4 + grel;
    gpos = rd(mgr + MGR_GROUP_OFF);
    ng = rd(group);
    TextBuf_Printf(o, "  group=%08lX groups=%lu active=%lu\n", group, ng, gpos);
    if (gpos >= ng || ng > 0x1000) return;
    rrel = rd(group + 4);
    if (!rrel) return;
    rec = group + 4 + rrel + gpos * 0xC;
    cnt = rd(rec);
    prel = rd(rec + 4);
    TextBuf_Printf(o, "  record=%08lX pages=%lu\n", rec, cnt);
    if (!prel || cnt == 0 || cnt > 0x1000) return;
    pages = rec + 4 + prel;
    for (i = 0; i < cnt && i < PAGES_MAX; i++) {
        page = pages + i * 0x1C;
        trel = rd(page + 0x14);
        TextBuf_Printf(o, "  page %lu @%08lX id=%08lX: ", i, page, rd(page + 0xC));
        if (trel) utf16_out(o, page + 0x14 + trel);
        TextBuf_Printf(o, "\n");
    }
}

// ---- report.json (tap WriteBundle, byte-for-byte layout) --------------------------------------
// Placement of a box on its screen, written on every `screen` row of report.json exactly as the
// session journal writes it (PARITY_CONTRACT.md section 1): same keys, same order, same units.
static void write_place(TextBuf *o, const MsText *t)
{
    float x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f;

    TextBuf_Printf(o, ", \"screen\": \"%s\", \"screen_src\": \"layout_size\"",
                   PaneGeom_ScreenOf(t->layoutWbits));
    if (PaneGeom_ScreenRect(&t->geom, t->layoutWbits, t->layoutHbits, &x, &y, &w, &h))
        TextBuf_Printf(o, ", \"screen_x\": %.1f, \"screen_y\": %.1f, \"screen_w\": %.1f, \"screen_h\": %.1f",
                       (double)x, (double)y, (double)w, (double)h);
    TextBuf_Printf(o, ", \"visible\": %s, \"alpha\": %lu, \"origin\": \"0x%02lX\"",
                   t->geom.visible ? "true" : "false", (u32)t->geom.alpha, (u32)t->geom.origin);
}

static void write_report_json(TextBuf *o, const char *ts, u32 mgr, u32 var, const MsResult *r,
                              const CrashSnapshot *crash, const MemReport *mem)
{
    u32 i, off;
    bool first = true;
    TextBuf_Printf(o, "{\n");
    TextBuf_Printf(o, "  \"reason\": \"%s\",\n", crash ? "crash" : "manual");
    TextBuf_Printf(o, "  \"ts\": \"%s\",\n", ts);
    TextBuf_Printf(o, "  \"base\": \"0x%08X\",\n", 0);
    TextBuf_Printf(o, "  \"pc\": \"0x%08lX\",\n  \"lr\": \"0x%08lX\",\n",
                   crash ? crash->regs[15] : 0, crash ? crash->regs[14] : 0);
    TextBuf_Printf(o, "  \"regs\": [");
    for (i = 0; i < 16; ++i)
        TextBuf_Printf(o, "%s\"0x%08lX\"", i ? ", " : "", crash ? crash->regs[i] : 0);
    TextBuf_Printf(o, "],\n");
    if (crash) {
        ReportCrash_Keys(o, crash);
        ReportCrash_CodeStack(o, crash);
    }
    TextBuf_Printf(o, "  \"packs\": [");
    TextBuf_Printf(o, "],\n");
    TextBuf_Printf(o, "  \"last_file\": \"%s\",\n", "");
    TextBuf_Printf(o, "  \"message\": {\"mgr\": \"0x%08lX\", \"variant\": \"0x%08lX\", \"empty\": %s, \"sub_raw\": [",
               mgr, var, var == 0 ? "true" : "false");
    for (off = 0; off < 0x20; off += 4) TextBuf_Printf(o, "%s\"0x%08lX\"", off ? ", " : "", var ? rd(var + off) : 0);
    TextBuf_Printf(o, "]},\n");
    TextBuf_Printf(o, "  \"screen\": [\n");
    for (i = 0; i < r->textCount; ++i) {
        const MsText *t = &r->texts[i];
        const char *txt = r->textPool + t->textOff;
        TextBuf_Printf(o, "    {\"pane\": \"");
        Json_Name(o, t->pane);
        TextBuf_Printf(o, "\", \"key\": \"0x%08lX\", \"layout_ptr\": \"0x%08lX\", \"layout_name\": \"", Json_Fnv1a(txt), t->layout);
        Json_Name(o, t->layoutName);
        TextBuf_Printf(o, "\", \"text\": \"");
        Json_Text(o, txt);
        // The five keys above are the tap's; the rest is the parity contract (PARITY_CONTRACT.md
        // §4), which the kit ignores when it does not know a key. 0 means "unknown".
        TextBuf_Printf(o, "\", \"w\": %.1f, \"h\": %.1f, \"xfont\": %.1f, \"yfont\": %.1f",
                       (double)PaneGeom_Float(t->geom.wbits), (double)PaneGeom_Float(t->geom.hbits),
                       (double)PaneGeom_Float(t->geom.xfbits), (double)PaneGeom_Float(t->geom.yfbits));
        write_place(o, t);
        TextBuf_Printf(o, ", \"arc\": \"");
        if (t->arcFiles) TextBuf_Printf(o, "%lu:%lu", t->arcFiles, t->arcBytes);
        TextBuf_Printf(o, "\", \"on_live_layout\": %s, \"via\": \"scan\", \"key_source\": \"fnv\"", t->layout ? "true" : "false");
        TextBuf_Printf(o, "}%s\n", i + 1 < r->textCount ? "," : "");
    }
    TextBuf_Printf(o, "  ]");
    TextBuf_Printf(o, ",\n  \"layouts\": [\n");
    for (i = 0; i < r->layoutCount; ++i) {
        const MsLayout *l = &r->layouts[i];
        TextBuf_Printf(o, "    {\"layout\": \"");
        Json_Name(o, l->name);
        TextBuf_Printf(o, "\", \"ptr\": \"0x%08lX\", \"root_w\": %.1f, \"root_h\": %.1f, \"screen\": \"%s\", \"arc_files\": %lu, \"arc_bytes\": %lu}%s\n",
                   l->addr, (double)PaneGeom_Float(l->wbits), (double)PaneGeom_Float(l->hbits),
                   PaneGeom_ScreenOf(l->wbits), l->arcFiles, l->arcBytes, i + 1 < r->layoutCount ? "," : "");
    }
    TextBuf_Printf(o, "  ]");
    // On a crash the register windows of the tap come first, then the message manager and its
    // variant, which the tap does not have. With no faulting thread only the last two exist.
    TextBuf_Printf(o, ",\n  \"memory\": [\n");
    if (crash) ReportCrash_Regions(o, crash, &first);
    Json_MemRow(o, "mgr", mgr, &first);
    Json_MemRow(o, "variant", var, &first);
    TextBuf_Printf(o, "\n  ]");
    // The plugin's own key (memreport.h): the game's heaps, the RAM history, the walk of h10m.
    TextBuf_Printf(o, ",\n  \"heap_memory\": ");
    MemReport_Json(o, mem, crash != 0);
    TextBuf_Printf(o, "\n}\n");
}

// ---- window_raw.txt (tap format, from the live layouts) ---------------------------------------
static void raw_head(TextBuf *o, u32 obj, u32 bytes, const char *indent)
{
    u32 off, j;
    for (off = 0; off < bytes; off += 0x10) {
        TextBuf_Printf(o, "%s+0x%02lX:", indent, off);
        for (j = 0; j < 0x10; j += 4) TextBuf_Printf(o, " %08lX", rd(obj + off + j));
        TextBuf_Printf(o, "\n");
    }
}

// tap: one block per distinct layout of the screen rows, in row order.
static void write_window_raw(TextBuf *o, const MsResult *r)
{
    char nm[MEMSCAN_NAME_MAX];
    u32 i, j, field, p, done = 0;
    bool seen;
    for (i = 0; i < r->textCount && done < RAW_LAYOUTS_MAX; ++i) {
        const MsText *l = &r->texts[i];
        if (l->layout == 0) continue;
        seen = false;
        for (j = 0; j < i; ++j) if (r->texts[j].layout == l->layout) { seen = true; break; }
        if (seen) continue;
        done++;
        TextBuf_Printf(o, "layout 0x%08lX  name=%s\n", l->layout, l->layoutName);
        raw_head(o, l->layout, 0x100, "  ");
        for (field = 0; field <= 0x14; field += 4) {
            p = rd(l->layout + field);
            if (!MemScan_Plausible(p)) continue;
            MemScan_NameAtSlot(p, nm, sizeof(nm));
            TextBuf_Printf(o, "  chase +0x%02lX -> 0x%08lX  name@+0x20=%s\n", field, p, nm);
            raw_head(o, p, 0x40, "      ");
        }
        TextBuf_Printf(o, "\n");
    }
}

// ---- plugin.txt -------------------------------------------------------------------------------
// The same identity the journal header carries, in a form a human reads at a glance.
static void write_fingerprint(TextBuf *o)
{
    const BuildFingerprint *fp = BuildFp_Get();
    const BuildTag *t = BuildTag_Get();

    if (t->state == BUILD_TAG_OK)
        TextBuf_Printf(o, "build_tag: %s %s %s%s\n", t->lang, t->label, BuildTag_VariantName(t->variant),
                       t->test ? " test" : "");
    else
        TextBuf_Printf(o, "build_tag: %s\n", t->state == BUILD_TAG_ABSENT ? "none" : "invalid");
    if (!fp->romfsOk && !fp->codeOk) {
        TextBuf_Printf(o, "build_fp=unavailable (no build tag, no installed.json manifest)\n");
        return;
    }
    TextBuf_Printf(o, "build_fp: romfs %lu files, %llu bytes, list_sha256=%s\n",
                   fp->files, fp->bytes, fp->romfsOk ? fp->listSha : "-");
    TextBuf_Printf(o, "build_fp: code.ips %lu bytes, crc32=%08lX, sha256=%s\n",
                   fp->codeSize, fp->codeCrc, fp->codeOk ? fp->codeSha : "-");
}

static void write_plugin_txt(TextBuf *o, const EnvReport *env, const char *human, u32 mgr, u32 var,
                             const MsResult *r, u32 ms, bool pngOk)
{
    u32 i, j, p;
    char file[132];
    TextBuf_Printf(o, "DQXI-PLUGIN-WINDOW 1\nplugin=%s\ntime=%s\n", PLUGIN_VERSION, human);
    TextBuf_Printf(o, "build=%lu code_ips_crc=%08lX env_ok=%d\n", env->build, env->codeIpsCrc, env->ok);
    TextBuf_Printf(o, "code_base_check=%s (0x%08lX = %08lX)\n",
               rd(PACK_LOADER) == PACK_LOADER_SIG ? "ok" : "MISMATCH", PACK_LOADER, rd(PACK_LOADER));
    TextBuf_Printf(o, "scan: %lu block(s), %lu bytes, %lu archive(s), %lu bflyt, %lu live layout(s), %lu text box(es), %lu ms\n",
               r->regionsScanned, r->bytesScanned, r->arcCount, r->rangeCount, r->layoutCount, r->textCount, ms);
    TextBuf_Printf(o, "screen.png=%s\n", pngOk ? "written" : "FAILED");
    write_fingerprint(o);
    TextBuf_Printf(o, "\n[message]\nmgr=%08lX variant=%08lX empty=%d\n", mgr, var, var == 0);
    if (mgr && var) write_message_pages(o, mgr, var);
    TextBuf_Printf(o, "\n[layouts] (live objects, name slot at +0x20, heap scan)\n");
    for (i = 0; i < r->layoutCount; ++i)
        TextBuf_Printf(o, "%08lX  %-32s %6.1f x %-6.1f arc %lu:%lu\n", r->layouts[i].addr, r->layouts[i].name,
                   (double)PaneGeom_Float(r->layouts[i].wbits), (double)PaneGeom_Float(r->layouts[i].hbits),
                   r->layouts[i].arcFiles, r->layouts[i].arcBytes);
    TextBuf_Printf(o, "\n[texts] (nw::lyt::TextBox objects: layout / pane / text)\n");
    for (i = 0; i < r->textCount; ++i)
        TextBuf_Printf(o, "%08lX  %-28s %-20s %s\n", r->texts[i].obj, r->texts[i].layoutName, r->texts[i].pane,
                   r->textPool + r->texts[i].textOff);
    TextBuf_Printf(o, "\n[archives] (SARC headers found in the heap; bflyt names listed)\n");
    for (i = 0; i < r->arcCount; ++i) {
        const MsArchive *a = &r->arcs[i];
        TextBuf_Printf(o, "SARC %08lX size=%lu files=%lu bflyt=%lu:", a->base, a->fileSize, a->count, a->bflytCount);
        p = a->sfnt;
        for (j = 0; j < a->count && j < 400; ++j) {
            MemScan_ReadName(p, 128, file, sizeof(file));
            if (!file[0]) break;
            p += ((u32)strlen(file) + 4) & ~3u;
            if (strstr(file, ".bflyt")) TextBuf_Printf(o, " %s", file);
        }
        TextBuf_Printf(o, "\n");
    }
}

// One bundle, two callers: the menu (reason "manual") and a crash (reason "crash", with the
// snapshot the handler left). Everything after the picture is identical, which is the point: the
// kit and the developer read one format (PARITY_CONTRACT.md §4).
static bool write_bundle(const EnvReport *env, const CrashSnapshot *crash, char *outDir, u32 outSize)
{
    char stamp[16], human[20], dir[128];
    u64 start = osGetTime(), now = start;
    u32 mgr, var, scanMs;
    MsResult r;
    TextBuf o;
    bool pngOk;
    MemReport mem;

    if (crash) {
        strncpy(stamp, crash->stamp, sizeof(stamp) - 1);
        stamp[sizeof(stamp) - 1] = 0;
    } else {
        FmtTimeStamp(now, stamp);
    }
    FmtTimeHuman(now, human);
    snprintf(dir, sizeof(dir), PLUGIN_REPORTS "/report_%s_%s", stamp, crash ? "crash" : "manual");
    FsuMkdir(PLUGIN_REPORTS);
    FsuMkdir(dir);
    if (outDir) { strncpy(outDir, dir, outSize - 1); outDir[outSize - 1] = 0; }

    // First: nothing else touches the screens. On a crash the live top buffer is what the player
    // saw; from the menu it holds the menu, so the overlay's captured game frame is used instead.
    pngOk = ScreenGrab_Png(dir, crash ? 0 : Overlay_GameTop());
    // Then the game's heaps, before anything else runs: memory.txt, mem_history.tsv, h10m_blocks.tsv.
    MemReport_Collect(&mem);
    MemReport_WriteFiles(&mem, dir, crash != 0);
    MemScan_Reset();
    mgr = read_mgr();
    var = mgr ? rd(mgr + MGR_VARIANT_OFF) : 0;
    if (!MemScan_Run(&r)) {
        LogPush(LK_CRASH, "window dump: out of memory");
        MemReport_Free(&mem);
        return false;
    }
    scanMs = (u32)(osGetTime() - start);
    if (TextBuf_Open(&o, 64 * 1024)) {
        write_report_json(&o, stamp, mgr, var, &r, crash, &mem);
        TextBuf_WriteTo(&o, dir, "report.json");
    }
    if (TextBuf_Open(&o, 64 * 1024)) { write_window_raw(&o, &r); TextBuf_WriteTo(&o, dir, "window_raw.txt"); }
    // The journal is what carries geometry and the build fingerprint to the kit's GUI; report.json
    // alone would be filed as a legacy capture (PARITY_CONTRACT.md §2).
    Journal_Write(dir, stamp, now, &r, scanMs);
    if (TextBuf_Open(&o, 32 * 1024)) {
        write_plugin_txt(&o, env, human, mgr, var, &r, scanMs, pngOk);
        TextBuf_WriteTo(&o, dir, "plugin.txt");
    }
    LogPushf(LK_INFO, "%s dump: %lu layout(s), %lu text(s), %lu ms -> %s",
             crash ? "crash" : "window", r.layoutCount, r.textCount, scanMs, stamp);
    MemScan_Free(&r);
    MemReport_Free(&mem);
    return true;
}

bool WindowDump_Write(const EnvReport *env, char *outDir, u32 outSize)
{
    return write_bundle(env, 0, outDir, outSize);
}

bool WindowDump_WriteCrash(const EnvReport *env, const CrashSnapshot *crash)
{
    return write_bundle(env, crash, 0, 0);
}
