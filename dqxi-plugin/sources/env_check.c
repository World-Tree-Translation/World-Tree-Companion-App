#include <3ds.h>
#include <string.h>
#include "env_check.h"
#include "common.h"
#include "fmt.h"
#include "crc32.h"
#include "fs_util.h"
#include "log_ring.h"
#include "build_tag.h"

static u8  s_fileBuf[0x4000];
static char s_status[1024];

static u32 perm_of(u32 addr)
{
    MemInfo mi;
    PageInfo pi;
    if (R_FAILED(svcQueryMemory(&mi, &pi, addr))) return 0xFFFFFFFFu;
    if (mi.state == MEMSTATE_FREE) return 0;
    return mi.perm;
}

static u32 crc_of_range(u32 lo, u32 hi)
{
    if (perm_of(lo) == 0xFFFFFFFFu || perm_of(lo) == 0) return 0;
    return Crc32_Buffer(0, (const u8 *)lo, hi - lo);
}

// "build": 4  -> 4 ; the file is small JSON, no parser needed for one integer.
static u32 build_from_installed(void)
{
    u32 n = FsuRead(INSTALLED_FILE, s_fileBuf, sizeof(s_fileBuf) - 1);
    const char *p;
    u32 v = 0;
    s_fileBuf[n] = 0;
    p = strstr((const char *)s_fileBuf, "\"build\"");
    if (!p) return 0;
    p += 7;
    while (*p == ' ' || *p == ':' ) p++;
    while (*p >= '0' && *p <= '9') { v = v * 10 + (u32)(*p - '0'); p++; }
    return v;
}

static bool is_branch_into(u32 word, u32 from, u32 lo, u32 hi)
{
    s32 imm;
    u32 target;
    if ((word & 0x0F000000u) != 0x0A000000u) return false;   // b / bl (any condition)
    imm = (s32)((word & 0x00FFFFFFu) << 8) >> 8;
    target = from + 8 + (u32)(imm << 2);
    return target >= lo && target < hi;
}

void EnvCheck_Run(EnvReport *out)
{
    const u32 *scratch = (const u32 *)KIT_SCRATCH_LO;
    u32 i;

    memset(out, 0, sizeof(*out));
    out->build       = BuildTag_Get()->state == BUILD_TAG_OK ? BuildTag_Get()->build : build_from_installed();
    out->codeIpsCrc  = Crc32_File(CODE_IPS_FILE);
    out->permText    = perm_of(GAME_TEXT_LO);
    out->permCave    = perm_of(KIT_CAVE_LO);
    out->permScratch = perm_of(KIT_SCRATCH_LO);
    out->permBss     = perm_of(GAME_DATA_HI);
    out->lumaZoneCrc = crc_of_range(LUMA_ZONE_LO, LUMA_ZONE_HI);
    out->caveCrc     = crc_of_range(KIT_CAVE_LO, KIT_CAVE_HI);
    out->scratchZero = true;
    if (out->permScratch & MEMPERM_READ) {
        for (i = 0; i < (KIT_SCRATCH_HI - KIT_SCRATCH_LO) / 4; i++) {
            if (scratch[i] != 0) { out->scratchZero = false; break; }
        }
    }
    out->hookWord  = (perm_of(FS_TRY_OPEN_FILE) & MEMPERM_READ) ? *(const u32 *)FS_TRY_OPEN_FILE : 0;
    // Luma copies its trampoline over the (zero) padding: a non-zero Luma zone means LayeredFS
    // is active. The hook site itself is the function start, which the pattern does not give.
    out->layeredFs = false;
    if (perm_of(LUMA_ZONE_LO) & MEMPERM_READ) {
        const u32 *zone = (const u32 *)LUMA_ZONE_LO;
        for (i = 0; i < (LUMA_ZONE_HI - LUMA_ZONE_LO) / 4; i++) {
            if (zone[i] != 0) { out->layeredFs = true; break; }
        }
    }
    (void)is_branch_into;
    // What must hold on a console: code read-only, scratch writable and untouched, and LayeredFS on
    // unless the build tag says the CIA variant (its translation is inside the game, not on the SD).
    out->ok = (out->permText & MEMPERM_WRITE) == 0
           && (out->permCave & MEMPERM_WRITE) == 0
           && (out->permScratch & MEMPERM_WRITE) != 0
           && out->scratchZero
           && (out->layeredFs || (BuildTag_Get()->state == BUILD_TAG_OK && BuildTag_Get()->variant == 2));
    // The scratch is zero in the file; it gets written only when the save-slot list is shown, so
    // a non-zero scratch at boot means something else wrote there.
}

static const char *perm_text(u32 perm)
{
    switch (perm & 7) {
        case 0: return "---";
        case 1: return "r--";
        case 2: return "-w-";
        case 3: return "rw-";
        case 4: return "--x";
        case 5: return "r-x";
        case 6: return "-wx";
        default: return "rwx";
    }
}

void EnvCheck_WriteStatus(const EnvReport *r, const char *handlerText)
{
    Fmt f;
    char human[20];

    FmtInit(&f, s_status, sizeof(s_status));
    FmtStr(&f, "DQXI-PLUGIN-STATUS 1\n");
    FmtStr(&f, "plugin=" PLUGIN_VERSION "\n");
    FmtTimeHuman(osGetTime(), human);
    FmtStr(&f, "time="); FmtStr(&f, human); FmtLine(&f);
    FmtStr(&f, "build="); FmtDec(&f, r->build); FmtLine(&f);
    {
        const BuildTag *t = BuildTag_Get();
        FmtStr(&f, "build_tag=");
        if (t->state == BUILD_TAG_OK) {
            FmtStr(&f, t->lang); FmtStr(&f, " "); FmtStr(&f, t->label);   // "b42", "v1", "v1.2"
            FmtStr(&f, " "); FmtStr(&f, BuildTag_VariantName(t->variant));
            if (t->test) FmtStr(&f, " test");
        } else {
            FmtStr(&f, t->state == BUILD_TAG_ABSENT ? "none" : "invalid");
        }
        FmtLine(&f);
    }
    FmtStr(&f, "code_ips_crc="); FmtHex32(&f, r->codeIpsCrc); FmtLine(&f);
    FmtStr(&f, "perm_text="); FmtStr(&f, perm_text(r->permText));
    FmtStr(&f, " perm_cave="); FmtStr(&f, perm_text(r->permCave));
    FmtStr(&f, " perm_scratch="); FmtStr(&f, perm_text(r->permScratch));
    FmtStr(&f, " perm_bss="); FmtStr(&f, perm_text(r->permBss)); FmtLine(&f);
    FmtStr(&f, "luma_zone_crc="); FmtHex32(&f, r->lumaZoneCrc);
    FmtStr(&f, " cave_crc="); FmtHex32(&f, r->caveCrc);
    FmtStr(&f, " scratch_zero="); FmtDec(&f, r->scratchZero ? 1 : 0); FmtLine(&f);
    FmtStr(&f, "layeredfs="); FmtDec(&f, r->layeredFs ? 1 : 0);
    FmtStr(&f, " hook_word="); FmtHex32(&f, r->hookWord); FmtLine(&f);
    FmtStr(&f, "handler="); FmtStr(&f, handlerText); FmtLine(&f);
    FmtStr(&f, "ok="); FmtDec(&f, r->ok ? 1 : 0); FmtLine(&f);
    FsuWrite(STATUS_FILE, s_status, f.len);
    LogPushf(LK_INFO, "env: build=%lu ips=%08lX text=%s cave=%s scratch=%s zero=%d lfs=%d ok=%d",
             r->build, r->codeIpsCrc, perm_text(r->permText), perm_text(r->permCave),
             perm_text(r->permScratch), r->scratchZero, r->layeredFs, r->ok);
}
