#include <3ds.h>
#include <stdio.h>
#include <string.h>
#include "session_journal.h"
#include "build_fp.h"
#include "build_tag.h"
#include "common.h"
#include "fmt.h"
#include "json_out.h"
#include "log_ring.h"
#include "memscan.h"
#include "pane_geom.h"
#include "textbuf.h"

#define JOURNAL_TITLE_ID  "0004000000199200"
#define JOURNAL_BUF       (192 * 1024)

// "AAAA-MM-JJTHH:MM:SS", the shape the tap writes for its local start time.
static void iso_local(u64 ms, char out[20])
{
    FmtTimeHuman(ms, out);
    out[10] = 'T';
}

// "build_tag" inside "mod", only when code.bin carries one (formats/build_tag.py in the kit).
static void write_tag(TextBuf *o)
{
    const BuildTag *t = BuildTag_Get();

    if (t->state != BUILD_TAG_OK) return;
    TextBuf_Printf(o, ",\"build_tag\":{\"lang\":\"%s\",\"build\":%lu,\"label\":\"%s\",\"variant\":\"%s\",\"test\":%s}",
                   t->lang, t->build, t->label, BuildTag_VariantName(t->variant), t->test ? "true" : "false");
}

static void write_mod(TextBuf *o)
{
    const BuildFingerprint *fp = BuildFp_Get();

    TextBuf_Printf(o, ",\"mod\":{\"code_patch\":");
    if (fp->codeOk)
        TextBuf_Printf(o, "{\"file\":\"code.ips\",\"size\":%lu,\"sha256\":\"%s\",\"crc32\":\"0x%08lX\"}",
                       fp->codeSize, fp->codeSha, fp->codeCrc);
    else
        TextBuf_Printf(o, "null");
    TextBuf_Printf(o, ",\"romfs\":");
    if (fp->romfsOk)
        TextBuf_Printf(o, "{\"files\":%lu,\"bytes\":%llu,\"list_sha256\":\"%s\"}",
                       fp->files, fp->bytes, fp->listSha);
    else
        TextBuf_Printf(o, "null");
    write_tag(o);
    TextBuf_Printf(o, "}");
}

static void write_header(TextBuf *o, u64 whenMs)
{
    char iso[20];

    iso_local(whenMs, iso);
    TextBuf_Printf(o, "{\"type\":\"session\",\"format\":\"dqxi-tap-session\",\"version\":1");
    TextBuf_Printf(o, ",\"started_local\":\"%s\"", iso);
    TextBuf_Printf(o, ",\"title_id\":\"%s\",\"mode\":\"3ds\",\"base\":\"0x00000000\"", JOURNAL_TITLE_ID);
    TextBuf_Printf(o, ",\"tap\":{\"scm_rev\":\"%s\",\"scm_desc\":\"dqxi-plugin %s (3DS, hook-free heap scan)\"}",
                   PLUGIN_VERSION, PLUGIN_VERSION);
    write_mod(o);
    TextBuf_Printf(o, "}\n");
}

// Where the box is on its screen, how visible it is, and which screen that is: the fields the
// kit's workshop needs to frame the box on screen.png (PARITY_CONTRACT.md §1 and §7).
static void write_place(TextBuf *o, const MsText *t)
{
    float x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f;

    TextBuf_Printf(o, ",\"screen\":\"%s\",\"screen_src\":\"layout_size\"",
                   PaneGeom_ScreenOf(t->layoutWbits));
    if (PaneGeom_ScreenRect(&t->geom, t->layoutWbits, t->layoutHbits, &x, &y, &w, &h))
        TextBuf_Printf(o, ",\"screen_x\":%.1f,\"screen_y\":%.1f,\"screen_w\":%.1f,\"screen_h\":%.1f",
                       (double)x, (double)y, (double)w, (double)h);
    TextBuf_Printf(o, ",\"visible\":%s,\"alpha\":%lu,\"origin\":\"0x%02lX\"",
                   t->geom.visible ? "true" : "false", (u32)t->geom.alpha, (u32)t->geom.origin);
}

// The identity, geometry and placement fields every box carries, in the tap's order.
static void write_box_fields(TextBuf *o, const MsText *t, const char *txt)
{
    TextBuf_Printf(o, "\"pane\":\"");
    Json_Name(o, t->pane);
    TextBuf_Printf(o, "\",\"key\":\"0x%08lX\",\"layout_ptr\":\"0x%08lX\",\"layout_name\":\"",
                   Json_Fnv1a(txt), t->layout);
    Json_Name(o, t->layoutName);
    TextBuf_Printf(o, "\",\"text\":\"");
    Json_Text(o, txt);
    TextBuf_Printf(o, "\",\"w\":%.1f,\"h\":%.1f,\"xfont\":%.1f,\"yfont\":%.1f",
                   (double)PaneGeom_Float(t->geom.wbits), (double)PaneGeom_Float(t->geom.hbits),
                   (double)PaneGeom_Float(t->geom.xfbits), (double)PaneGeom_Float(t->geom.yfbits));
    write_place(o, t);
    // The engine's integer message key is only an argument of a call: the plugin hooks nothing, so
    // it writes a FNV-1a of the text and says so (QUESTIONS_GHIDRA_2026-10-13.md Q5).
    TextBuf_Printf(o, ",\"key_source\":\"fnv\"");
}

static void write_arc(TextBuf *o, u32 files, u32 bytes)
{
    TextBuf_Printf(o, "\"");
    if (files) TextBuf_Printf(o, "%lu:%lu", files, bytes);
    TextBuf_Printf(o, "\"");
}

static void write_boxes(TextBuf *o, const MsResult *r)
{
    const MsText *t;
    u32 i;

    for (i = 0; i < r->textCount; ++i) {
        t = &r->texts[i];
        TextBuf_Printf(o, "{\"type\":\"box\",\"t\":0.0,");
        write_box_fields(o, t, r->textPool + t->textOff);
        TextBuf_Printf(o, ",\"arc\":");
        write_arc(o, t->arcFiles, t->arcBytes);
        TextBuf_Printf(o, "}\n");
    }
}

// How many text boxes a live layout owns; a layout with none is still listed, as the tap does.
static u32 boxes_of(const MsResult *r, u32 layoutAddr)
{
    u32 i, n = 0;

    for (i = 0; i < r->textCount; ++i) if (r->texts[i].layout == layoutAddr) n++;
    return n;
}

static void write_screen(TextBuf *o, const MsResult *r, u32 scanMs)
{
    const MsLayout *l;
    const MsText *t;
    u32 i;

    TextBuf_Printf(o, "{\"type\":\"screen\",\"t\":%lu.%lu,\"layouts\":[", scanMs / 1000, (scanMs / 100) % 10);
    for (i = 0; i < r->layoutCount; ++i) {
        l = &r->layouts[i];
        TextBuf_Printf(o, "%s{\"layout\":\"", i ? "," : "");
        Json_Name(o, l->name);
        TextBuf_Printf(o, "\",\"arc\":");
        write_arc(o, l->arcFiles, l->arcBytes);
        TextBuf_Printf(o, ",\"root_w\":%.1f,\"root_h\":%.1f,\"screen\":\"%s\",\"count\":%lu}",
                       (double)PaneGeom_Float(l->wbits), (double)PaneGeom_Float(l->hbits),
                       PaneGeom_ScreenOf(l->wbits), boxes_of(r, l->addr));
    }
    TextBuf_Printf(o, "],\"boxes\":[");
    for (i = 0; i < r->textCount; ++i) {
        t = &r->texts[i];
        TextBuf_Printf(o, "%s{", i ? "," : "");
        write_box_fields(o, t, r->textPool + t->textOff);
        // Every box here comes from the heap scan, never from a hook: say so, as the emulator
        // does for the boxes its own scan found (PARITY_CONTRACT.md §5).
        TextBuf_Printf(o, ",\"on_live_layout\":%s,\"via\":\"scan\"}", t->layout ? "true" : "false");
    }
    TextBuf_Printf(o, "]}\n");
}

// The tap's cross-check line: what the hook-free scan saw, so a console capture says plainly how
// much of the heap it covered (PARITY_CONTRACT.md §5).
static void write_scan(TextBuf *o, const MsResult *r, u32 scanMs)
{
    TextBuf_Printf(o, "{\"type\":\"scan\",\"t\":%lu.%lu,\"archives\":%lu,\"bflyt\":%lu,\"layouts\":%lu,"
                      "\"boxes\":%lu,\"bytes\":%lu,\"blocks\":%lu,\"ms\":%lu}\n",
                   scanMs / 1000, (scanMs / 100) % 10, r->arcCount, r->rangeCount, r->layoutCount,
                   r->textCount, r->bytesScanned, r->regionsScanned, scanMs);
}

bool Journal_Write(const char *dir, const char *stamp, u64 whenMs, const MsResult *r, u32 scanMs)
{
    char name[64];
    TextBuf o;

    if (!TextBuf_Open(&o, JOURNAL_BUF)) {
        LogPush(LK_CRASH, "journal: out of memory");
        return false;
    }
    write_header(&o, whenMs);
    write_scan(&o, r, scanMs);
    write_boxes(&o, r);
    write_screen(&o, r, scanMs);
    TextBuf_Printf(&o, "{\"type\":\"session_end\",\"t\":%lu.%lu,\"box_lines\":%lu,\"screen_lines\":1,"
                       "\"var_lines\":0}\n",
                   scanMs / 1000, (scanMs / 100) % 10, r->textCount);
    snprintf(name, sizeof(name), "dqxi_tap_session_%s.jsonl", stamp);
    TextBuf_WriteTo(&o, dir, name);
    return true;
}
