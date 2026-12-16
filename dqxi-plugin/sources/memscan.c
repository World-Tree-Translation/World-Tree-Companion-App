#include <3ds.h>
#include <stdlib.h>
#include <string.h>
#include "memscan.h"
#include "pane_geom.h"
#include "utf16.h"

#define SARC_MAGIC   0x43524153u   // "SARC"
#define SFAT_MAGIC   0x54414653u   // "SFAT"
#define FLYT_MAGIC   0x54594C46u   // "FLYT"
#define PAN1_MAGIC   0x316E6170u   // "pan1"
#define NAME_SLOT    0x20u         // tap kLayoutNameOff
#define TEXTBOX_VT   0x00781554u   // nw::lyt::TextBox vtable (FUN_0053fa88)
#define LAYOUT_VT    0x0078144Cu   // nw::lyt::Layout vtable, posed only by its ctor 0x53DE78
#define LAYOUT_W     0x18u         // layout width / height (float32, from lyt1)
#define LAYOUT_H     0x1Cu
#define PANE_NAME    0x80u
#define PANE_PARENT  0x0Cu
#define TB_BUFFER    0xA4u
#define TB_LENGTH    0xCEu
#define LAYOUT_ROOT  0x10u

// Where the game's heaps live (application heap, then the linear heap that holds the layout
// objects: the tap measured them at 0x33000000..0x34200000, a subset of this window).
static const u32 kWindows[2][2] = {
    { 0x08000000u, 0x10000000u },
    { 0x30000000u, 0x40000000u },
};

static u32 s_lo, s_hi;   // cached readable block [s_lo, s_hi)

void MemScan_Reset(void)
{
    s_lo = s_hi = 0;
}

// True when [addr, addr+len) lies in one mapped, readable block.
static bool readable(u32 addr, u32 len)
{
    MemInfo mi;
    PageInfo pi;
    if (addr + len < addr) return false;
    if (addr >= s_lo && addr + len <= s_hi) return true;
    if (R_FAILED(svcQueryMemory(&mi, &pi, addr))) return false;
    if (mi.state == MEMSTATE_FREE || !(mi.perm & MEMPERM_READ)) return false;
    s_lo = mi.base_addr;
    s_hi = mi.base_addr + mi.size;
    return addr + len <= s_hi;
}

bool MemScan_Read32(u32 addr, u32 *out)
{
    if ((addr & 3) || !readable(addr, 4)) return false;
    *out = *(volatile u32 *)addr;
    return true;
}

bool MemScan_Read16(u32 addr, u16 *out)
{
    if ((addr & 1) || !readable(addr, 2)) return false;
    *out = *(volatile u16 *)addr;
    return true;
}

bool MemScan_Read8(u32 addr, u8 *out)
{
    if (!readable(addr, 1)) return false;
    *out = *(volatile u8 *)addr;
    return true;
}

bool MemScan_Plausible(u32 v)
{
    return v >= 0x00100000u && v < 0x40000000u;
}

void MemScan_ReadName(u32 addr, u32 max, char *out, u32 outSize)
{
    u32 i;
    u8 c = 0;
    out[0] = 0;
    if (addr == 0) return;
    for (i = 0; i < max && i + 1 < outSize; i++) {
        if (!MemScan_Read8(addr + i, &c)) { out[0] = 0; return; }
        if (c == 0) break;
        if (c < 0x20 || c > 0x7E) { out[0] = 0; return; }
        out[i] = (char)c;
    }
    out[i < outSize ? i : outSize - 1] = 0;
}

void MemScan_NameAtSlot(u32 obj, char *out, u32 outSize)
{
    u32 p = 0;
    out[0] = 0;
    if (!MemScan_Read32(obj + NAME_SLOT, &p) || !MemScan_Plausible(p)) return;
    MemScan_ReadName(p, 48, out, outSize);
}

// ---- archives (tap NoteArchiveFrom, applied to every SARC header found) ----------------------
static void try_archive(u32 base, MsResult *r)
{
    u16 hlen = 0, shlen = 0, count = 0;
    u32 fsize = 0, doff = 0, sfat = 0;
    MsArchive *a;
    u32 i;

    for (i = 0; i < r->arcCount; i++) if (r->arcs[i].base == base) return;
    if (r->arcCount >= MEMSCAN_MAX_ARCS) return;
    if (!MemScan_Read16(base + 0x04, &hlen) || !MemScan_Read32(base + 0x08, &fsize)
        || !MemScan_Read32(base + 0x0C, &doff) || hlen != 0x14 || doff >= fsize) return;
    if (!MemScan_Read32(base + hlen, &sfat) || sfat != SFAT_MAGIC
        || !MemScan_Read16(base + hlen + 0x04, &shlen) || !MemScan_Read16(base + hlen + 0x06, &count)
        || !shlen || !count) return;
    a = &r->arcs[r->arcCount++];
    a->base = base;
    a->fileSize = fsize;
    a->dataOff = doff;
    a->count = count;
    a->sfat = base + hlen + shlen;
    a->sfnt = a->sfat + 16u * count + 8u;   // skip the SFNT header
    a->bflytCount = 0;
}

// Calls fn(lo, hi, r) for each readable block intersecting the heap windows.
static void for_each_block(void (*fn)(u32, u32, MsResult *), MsResult *r)
{
    MemInfo mi;
    PageInfo pi;
    u32 w, addr, end, lo, hi;
    for (w = 0; w < 2; w++) {
        addr = kWindows[w][0];
        end = kWindows[w][1];
        while (addr < end) {
            if (R_FAILED(svcQueryMemory(&mi, &pi, addr)) || mi.size == 0) break;
            lo = addr > mi.base_addr ? addr : mi.base_addr;
            hi = mi.base_addr + mi.size < end ? mi.base_addr + mi.size : end;
            if (mi.state != MEMSTATE_FREE && (mi.perm & MEMPERM_READ) && hi > lo) {
                fn(lo, hi, r);
                r->regionsScanned++;
                r->bytesScanned += hi - lo;
            }
            if (mi.base_addr + mi.size <= addr) break;
            addr = mi.base_addr + mi.size;
        }
    }
}

static void scan_sarc(u32 lo, u32 hi, MsResult *r)
{
    u32 a;
    for (a = (lo + 3) & ~3u; a + 0x20 <= hi; a += 4)
        if (*(volatile u32 *)a == SARC_MAGIC) try_archive(a, r);
}

// ---- .bflyt ranges (tap BflytRanges + RootSize) ----------------------------------------------
static bool root_size(u32 lo, u32 hi, u32 *wbits, u32 *hbits)
{
    u32 magic = 0, p = lo + 0x14, m = 0, sz = 0;
    int guard;
    if (!MemScan_Read32(lo, &magic) || magic != FLYT_MAGIC) return false;
    for (guard = 0; guard < 1024 && p + 8 <= hi; ++guard) {
        if (!MemScan_Read32(p, &m) || !MemScan_Read32(p + 4, &sz) || sz < 8 || p + sz > hi) return false;
        if (m == PAN1_MAGIC)
            return MemScan_Read32(p + 8 + 0x44, wbits) && MemScan_Read32(p + 8 + 0x48, hbits);
        p += sz;
    }
    return false;
}

static void add_ranges(MsArchive *a, MsResult *r)
{
    char file[132];
    u32 p = a->sfnt, i, len, s = 0, e = 0, b;
    MsRange *rg;
    for (i = 0; i < a->count && r->rangeCount < MEMSCAN_MAX_RANGES; ++i) {
        MemScan_ReadName(p, 128, file, sizeof(file));
        if (!file[0]) break;
        len = (u32)strlen(file);
        p += (len + 4) & ~3u;
        if (len < 7 || strcmp(file + len - 6, ".bflyt") != 0) continue;
        if (!MemScan_Read32(a->sfat + i * 16 + 8, &s) || !MemScan_Read32(a->sfat + i * 16 + 12, &e) || e <= s)
            continue;
        rg = &r->ranges[r->rangeCount];
        rg->lo = a->base + a->dataOff + s;
        rg->hi = a->base + a->dataOff + e;
        if (!root_size(rg->lo, rg->hi, &rg->wbits, &rg->hbits)) continue;
        rg->arcFiles = a->count;
        rg->arcBytes = a->fileSize;
        for (b = len; b > 0 && file[b - 1] != '/'; b--) {}
        len = len - 6 - b;
        if (len >= MEMSCAN_NAME_MAX) len = MEMSCAN_NAME_MAX - 1;
        memcpy(rg->name, file + b, len);
        rg->name[len] = 0;
        a->bflytCount++;
        r->rangeCount++;
    }
}

static int cmp_range(const void *x, const void *y)
{
    const MsRange *a = (const MsRange *)x, *b = (const MsRange *)y;
    return a->lo < b->lo ? -1 : a->lo > b->lo ? 1 : 0;
}

// ---- live layout objects (tap ScanLiveLayoutsFromRanges) -------------------------------------
static u32 s_spanLo, s_spanHi;

static const MsRange *range_of(u32 v, const MsResult *r)
{
    u32 lo = 0, hi = r->rangeCount, mid;
    while (lo < hi) {
        mid = (lo + hi) / 2;
        if (v < r->ranges[mid].lo) hi = mid;
        else if (v >= r->ranges[mid].hi) lo = mid + 1;
        else return &r->ranges[mid];
    }
    return 0;
}

static bool already_known(u32 obj, const MsResult *r)
{
    u32 i;

    for (i = 0; i < r->layoutCount; ++i) if (r->layouts[i].addr == obj) return true;
    return false;
}

// A live layout, recognised by its vtable: 0x78144C is posed only by lyt_Layout_ctor 0x53DE78 and
// by the destructor, so a root pane (+0x10) that is not null tells a live object from a dead one
// (QUESTIONS_GHIDRA_2026-10-13.md Q8). Its name is a C string INSIDE the loaded .bflyt, pointed to
// by +0x20, which is what gives the archive it came from.
static void add_layout(u32 obj, MsResult *r)
{
    u32 root = 0, name = 0;
    const MsRange *rg;
    MsLayout *l;

    if (r->layoutCount >= MEMSCAN_MAX_LAYOUTS || already_known(obj, r)) return;
    if (!MemScan_Read32(obj + LAYOUT_ROOT, &root) || !MemScan_Plausible(root)) return;
    if (!MemScan_Read32(obj + NAME_SLOT, &name) || !MemScan_Plausible(name)) return;
    l = &r->layouts[r->layoutCount];
    memset(l, 0, sizeof(*l));
    l->addr = obj;
    if (!MemScan_Read32(obj + LAYOUT_W, &l->wbits)) l->wbits = 0;
    if (!MemScan_Read32(obj + LAYOUT_H, &l->hbits)) l->hbits = 0;
    rg = range_of(name, r);
    if (rg) {
        l->arcFiles = rg->arcFiles; l->arcBytes = rg->arcBytes;
        memcpy(l->name, rg->name, sizeof(l->name));
    } else {
        MemScan_ReadName(name, MEMSCAN_NAME_MAX - 1, l->name, sizeof(l->name));
        if (l->name[0] == 0) return;
    }
    r->layoutCount++;
}

static void scan_layouts(u32 lo, u32 hi, MsResult *r)
{
    u32 slot, v, w = 0, h = 0, obj;
    const MsRange *rg;
    MsLayout *l;
    for (slot = (lo + 3) & ~3u; slot + 4 <= hi; slot += 4) {
        v = *(volatile u32 *)slot;
        if (v == TEXTBOX_VT) {
            if (r->textCount < MEMSCAN_MAX_TEXTS) r->texts[r->textCount++].obj = slot;
            continue;
        }
        if (v == LAYOUT_VT) {
            add_layout(slot, r);
            continue;
        }
        if (r->layoutCount >= MEMSCAN_MAX_LAYOUTS) continue;
        if (v < s_spanLo || v >= s_spanHi) continue;       // cheap reject: not inside any .bflyt
        if (slot < lo + NAME_SLOT) continue;
        rg = range_of(v, r);
        if (!rg) continue;
        obj = slot - NAME_SLOT;
        if (!MemScan_Read32(obj + 0x18, &w) || !MemScan_Read32(obj + 0x1C, &h)
            || w != rg->wbits || h != rg->hbits) continue;
        if (already_known(obj, r)) continue;
        l = &r->layouts[r->layoutCount++];
        memset(l, 0, sizeof(*l));
        l->addr = obj;
        l->wbits = w; l->hbits = h;
        l->arcFiles = rg->arcFiles; l->arcBytes = rg->arcBytes;
        memcpy(l->name, rg->name, sizeof(l->name));
    }
}

// First ancestor-candidate lookup: the live layout whose root pane (+0x10) is `pane`.
static const MsLayout *layout_with_root(u32 pane, const MsResult *r)
{
    u32 i, root = 0;
    for (i = 0; i < r->layoutCount; ++i)
        if (MemScan_Read32(r->layouts[i].addr + LAYOUT_ROOT, &root) && root == pane) return &r->layouts[i];
    return 0;
}

static void resolve_texts(MsResult *r)
{
    u32 i, keep = 0, p = 0, depth, ptr = 0, n;
    u16 len = 0;
    const MsLayout *owner;
    MsText t;
    for (i = 0; i < r->textCount; ++i) {
        t = r->texts[i];
        MemScan_ReadName(t.obj + PANE_NAME, 0x19, t.pane, sizeof(t.pane));
        if (!MemScan_Read32(t.obj + TB_BUFFER, &ptr) || !MemScan_Plausible(ptr)
            || !MemScan_Read16(t.obj + TB_LENGTH, &len) || len == 0) continue;
        if (r->textPoolUsed + 8 >= MEMSCAN_TEXT_POOL) break;
        n = Utf16_Decode(ptr, len < MEMSCAN_TEXT_UNITS ? len : MEMSCAN_TEXT_UNITS,
                                r->textPool + r->textPoolUsed, MEMSCAN_TEXT_POOL - r->textPoolUsed);
        if (n == 0) continue;
        owner = 0;
        if (!MemScan_Read32(t.obj + PANE_PARENT, &p)) p = 0;
        for (depth = 0; p && depth < 40 && !owner; ++depth) {
            owner = layout_with_root(p, r);
            if (!owner && !MemScan_Read32(p + PANE_PARENT, &p)) p = 0;
        }
        t.textOff = r->textPoolUsed;
        r->textPoolUsed += n + 1;
        t.layout = owner ? owner->addr : 0;
        t.layoutName = owner ? owner->name : "";
        t.arcFiles = owner ? owner->arcFiles : 0;
        t.arcBytes = owner ? owner->arcBytes : 0;
        PaneGeom_Read(t.obj, &t.geom);
        t.layoutWbits = owner ? owner->wbits : 0;
        t.layoutHbits = owner ? owner->hbits : 0;
        r->texts[keep++] = t;
    }
    r->textCount = keep;
}

bool MemScan_Run(MsResult *r)
{
    u32 i;
    memset(r, 0, sizeof(*r));
    r->arcs = (MsArchive *)malloc(sizeof(MsArchive) * MEMSCAN_MAX_ARCS);
    r->ranges = (MsRange *)malloc(sizeof(MsRange) * MEMSCAN_MAX_RANGES);
    r->layouts = (MsLayout *)malloc(sizeof(MsLayout) * MEMSCAN_MAX_LAYOUTS);
    r->texts = (MsText *)malloc(sizeof(MsText) * MEMSCAN_MAX_TEXTS);
    r->textPool = (char *)malloc(MEMSCAN_TEXT_POOL);
    if (!r->arcs || !r->ranges || !r->layouts || !r->texts || !r->textPool) { MemScan_Free(r); return false; }
    MemScan_Reset();
    for_each_block(scan_sarc, r);
    for (i = 0; i < r->arcCount; i++) add_ranges(&r->arcs[i], r);
    if (r->rangeCount == 0) return true;
    qsort(r->ranges, r->rangeCount, sizeof(MsRange), cmp_range);
    s_spanLo = r->ranges[0].lo;
    s_spanHi = 0;
    for (i = 0; i < r->rangeCount; i++) if (r->ranges[i].hi > s_spanHi) s_spanHi = r->ranges[i].hi;
    r->bytesScanned = 0;
    r->regionsScanned = 0;
    for_each_block(scan_layouts, r);
    resolve_texts(r);
    return true;
}

void MemScan_Free(MsResult *r)
{
    free(r->arcs); free(r->ranges); free(r->layouts); free(r->texts); free(r->textPool);
    r->arcs = 0; r->ranges = 0; r->layouts = 0; r->texts = 0; r->textPool = 0;
}
