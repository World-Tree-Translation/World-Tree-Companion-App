#include <3ds.h>
#include <string.h>
#include "crash_handler.h"
#include "common.h"
#include "fmt.h"
#include "fs_util.h"
#include "log_ring.h"
#include "plgldr.h"
#include "symbols.h"
#include "bug_bundle.h"
#include "memhist.h"

// ---- state shared with the handler (all static, nothing allocated at crash time) --------------
#define REPORT_CAP       0x4000
#define CODE_WORDS       16
#define STACK_WORDS      64

static ERRF_ExceptionData s_excData;          // the kernel fills this before entering the handler
static char               s_report[REPORT_CAP];
static char               s_summary[160];
static Handle             s_file;              // pre-opened PENDING_FILE, 0 when unavailable
static vu32               s_inHandler;
static u32                s_mainTls;
static u32                s_selfTls;
static u32                s_build;
static u32                s_codeIpsCrc;
static char               s_describe[96];
static CrashSnapshot      s_snap;
static CrashBundleWriter  s_bundleWriter;

// ---- zones ------------------------------------------------------------------------------------
static const char *zone_of(u32 a)
{
    if (a >= LUMA_ZONE_LO && a < LUMA_ZONE_HI)     return "luma_trampoline";
    if (a >= KIT_CAVE_LO && a < KIT_CAVE_HI)       return "kit_cave";
    if (a >= GAME_TEXT_LO && a < GAME_TEXT_END)    return "text";
    if (a >= GAME_TEXT_HI && a < GAME_RO_END)      return "rodata";
    if (a >= GAME_RO_END && a < GAME_RO_HI)        return "rodata_pad";
    if (a >= KIT_SCRATCH_LO && a < KIT_SCRATCH_HI) return "data_scratch";
    if (a >= GAME_RO_HI && a < GAME_DATA_HI)       return "data";
    if (a >= GAME_DATA_HI && a < GAME_BSS_HI)      return "bss";
    if (a >= GAME_HEAP_LO && a < GAME_HEAP_HI)     return "heap";
    if (a >= GAME_LINEAR_LO && a < GAME_LINEAR_HI) return "linear";
    if (a >= 0x1FF80000u && a < 0x20000000u)       return "tls_or_shared";
    if (a < 0x1000)                                return "null_page";
    return "unknown";
}

static const char *type_name(u32 type)
{
    switch (type) {
        case ERRF_EXCEPTION_PREFETCH_ABORT: return "prefetch_abort";
        case ERRF_EXCEPTION_DATA_ABORT:     return "data_abort";
        case ERRF_EXCEPTION_UNDEFINED:      return "undefined";
        case ERRF_EXCEPTION_VFP:            return "vfp";
        default:                            return "unknown";
    }
}

// DFSR/IFSR status bits (ARMv6, bits 3:0 + bit 10). Only the cases worth a sentence.
static const char *fault_name(u32 fsr)
{
    u32 status = (fsr & 0xF) | ((fsr >> 6) & 0x10);
    switch (status) {
        case 0x1: return "alignment fault";
        case 0x5: return "translation fault (unmapped page)";
        case 0x7: return "translation fault (unmapped page)";
        case 0xD: return "permission fault (section)";
        case 0xF: return "permission fault (page)";
        case 0x3: return "access flag fault";
        default:  return "fault";
    }
}

static bool readable(u32 addr)
{
    MemInfo mi;
    PageInfo pi;
    if (R_FAILED(svcQueryMemory(&mi, &pi, addr))) return false;
    if (mi.state == MEMSTATE_FREE) return false;
    if (!(mi.perm & MEMPERM_READ)) return false;
    return addr >= mi.base_addr && addr + 4 <= mi.base_addr + mi.size;
}

static void dump_words(Fmt *f, const char *title, u32 from, u32 count)
{
    u32 i;
    FmtChar(f, '['); FmtStr(f, title); FmtStr(f, "] from "); FmtHex32(f, from); FmtLine(f);
    for (i = 0; i < count; i++) {
        u32 a = from + i * 4;
        if ((i & 7) == 0) { FmtHex32(f, a); FmtStr(f, ": "); }
        if (readable(a)) FmtHex32(f, *(volatile u32 *)a); else FmtStr(f, "????????");
        FmtChar(f, (i & 7) == 7 ? '\n' : ' ');
    }
    if (count & 7) FmtLine(f);
}

static void build_summary(Fmt *f, const ERRF_ExceptionInfo *e, const CpuRegisters *r)
{
    const char *zpc = zone_of(r->pc);
    const char *zfar = zone_of(e->far);
    const Symbol *sym = Symbols_Find(r->pc);
    bool write = (e->type == ERRF_EXCEPTION_DATA_ABORT) && ((e->fsr & (1u << 11)) != 0);

    if (e->type == ERRF_EXCEPTION_DATA_ABORT) {
        FmtStr(f, write ? "Write" : "Read");
        FmtStr(f, " fault, "); FmtStr(f, fault_name(e->fsr));
        FmtStr(f, ", at "); FmtHex32(f, e->far); FmtStr(f, " ("); FmtStr(f, zfar); FmtChar(f, ')');
    } else if (e->type == ERRF_EXCEPTION_PREFETCH_ABORT) {
        FmtStr(f, "Jump to invalid code, "); FmtStr(f, fault_name(e->fsr));
    } else if (e->type == ERRF_EXCEPTION_UNDEFINED) {
        FmtStr(f, "Undefined instruction");
    } else {
        FmtStr(f, "VFP exception");
    }
    FmtStr(f, " from "); FmtHex32(f, r->pc); FmtStr(f, " ("); FmtStr(f, zpc);
    if (sym) { FmtStr(f, ", "); FmtStr(f, sym->label); }
    FmtChar(f, ')');
}

static void write_report(const ERRF_ExceptionInfo *e, const CpuRegisters *r)
{
    Fmt f;
    Fmt s;
    char human[20];
    u32 i;
    u32 written = 0;
    const Symbol *sym;
    u32 codeFrom;

    FmtInit(&s, s_summary, sizeof(s_summary));
    build_summary(&s, e, r);

    FmtInit(&f, s_report, sizeof(s_report));
    FmtStr(&f, "DQXI-PLUGIN-CRASH 1\n");
    FmtStr(&f, "plugin=" PLUGIN_VERSION "\n");
    FmtTimeHuman(osGetTime(), human);
    FmtStr(&f, "time="); FmtStr(&f, human); FmtLine(&f);
    FmtStr(&f, "build="); FmtDec(&f, s_build); FmtLine(&f);
    FmtStr(&f, "code_ips_crc="); FmtHex32(&f, s_codeIpsCrc); FmtLine(&f);
    FmtStr(&f, "type="); FmtStr(&f, type_name(e->type)); FmtLine(&f);
    FmtKeyHex(&f, "pc", r->pc); FmtKeyHex(&f, "lr", r->lr); FmtKeyHex(&f, "sp", r->sp);
    FmtKeyHex(&f, "far", e->far); FmtKeyHex(&f, "fsr", e->fsr); FmtKeyHex(&f, "cpsr", r->cpsr); FmtLine(&f);
    FmtStr(&f, "zone_pc="); FmtStr(&f, zone_of(r->pc)); FmtLine(&f);
    FmtStr(&f, "zone_far="); FmtStr(&f, zone_of(e->far)); FmtLine(&f);
    sym = Symbols_Find(r->pc);
    if (sym) { FmtStr(&f, "symbol_pc="); FmtStr(&f, sym->label); FmtLine(&f); }
    sym = Symbols_Find(e->far);
    if (sym) { FmtStr(&f, "symbol_far="); FmtStr(&f, sym->label); FmtLine(&f); }
    FmtStr(&f, "summary="); FmtStr(&f, s_summary); FmtLine(&f);
    for (i = 0; i < 13; i++) {
        FmtChar(&f, 'r'); FmtDec(&f, i); FmtChar(&f, '='); FmtHex32(&f, r->r[i]);
        FmtChar(&f, (i % 4 == 3) ? '\n' : ' ');
    }
    FmtLine(&f);
    FmtKeyHex(&f, "fpexc", e->fpexc); FmtKeyHex(&f, "fpinst", e->fpinst); FmtKeyHex(&f, "fpinst2", e->fpinst2); FmtLine(&f);

    codeFrom = r->pc - (CODE_WORDS - 1) * 4;
    dump_words(&f, "code", codeFrom, CODE_WORDS);
    dump_words(&f, "stack", r->sp & ~3u, STACK_WORDS);

    // The game's heaps now (bounded free-list walks, no allocation), the lowest values since the
    // start and the last seconds of the RAM history (memhist.h). About 1.5 KB.
    MemHist_CrashSection(&f, osGetTime());

    FmtStr(&f, "[breadcrumbs]\n");
    LogFormatRaw(&f);

    if (s_file) {
        FSFILE_Write(s_file, &written, 0, s_report, f.len, FS_WRITE_FLUSH | FS_WRITE_UPDATE_TIME);
        FSFILE_Close(s_file);
        s_file = 0;
    }
}

// Copies the facts the plugin thread needs for the bundle. Only static storage and pointers to
// constants are used: no allocation, no formatting library.
static void save_snapshot(const ERRF_ExceptionInfo *e, const CpuRegisters *r)
{
    const Symbol *sym;
    u32 i;

    for (i = 0; i < 13; i++) s_snap.regs[i] = r->r[i];
    s_snap.regs[13] = r->sp;
    s_snap.regs[14] = r->lr;
    s_snap.regs[15] = r->pc;
    s_snap.cpsr = r->cpsr;
    s_snap.far = e->far;
    s_snap.fsr = e->fsr;
    s_snap.fpexc = e->fpexc;
    s_snap.fpinst = e->fpinst;
    s_snap.fpinst2 = e->fpinst2;
    FmtTimeStamp(osGetTime(), s_snap.stamp);
    s_snap.type = type_name(e->type);
    s_snap.zonePc = zone_of(r->pc);
    s_snap.zoneFar = zone_of(e->far);
    sym = Symbols_Find(r->pc);
    s_snap.symbolPc = sym ? sym->label : "";
    sym = Symbols_Find(e->far);
    s_snap.symbolFar = sym ? sym->label : "";
    s_snap.summary = s_summary;
    __dsb();
    s_snap.pending = true;
}

const CrashSnapshot *CrashHandler_TakeSnapshot(void)
{
    if (!s_snap.pending) return 0;
    s_snap.pending = false;
    return &s_snap;
}

void CrashHandler_SetBundleWriter(CrashBundleWriter fn)
{
    s_bundleWriter = fn;
}

// Entered by the kernel on the faulting thread. TLS+0x44 = 1 and TLS+0x48 = 1 (3dbrew: "use
// aligned SP"): the kernel pushes the ERRF_ExceptionData on the faulting thread's OWN stack and
// passes r0 = &info, r1 = &registers (libctru's RUN_HANDLER_ON_FAULTING_STACK and
// WRITE_DATA_TO_FAULTING_STACK). Nothing the kernel writes lives in the plugin's memory block.
// Console test of 0.2.1 (2026-09-22): Luma dump of a KERNEL-mode abort (cpsr 0x193) during a
// cache operation on 0x07000180..0x070001C0 (plugin code) whose translation entry was gone
// (DFSR 0x80C), no report written: the plugin block was already unmapped when the kernel touched it.
static void handler_entry(ERRF_ExceptionInfo *excep, CpuRegisters *regs)
{
    if (__atomic_exchange_n(&s_inHandler, 1, __ATOMIC_ACQ_REL)) {
        while (1) svcSleepThread(1000000000ULL);   // a fault inside the handler: stay quiet
    }
    if (excep == 0 || regs == 0) {
        excep = &s_excData.excep;
        regs = &s_excData.regs;
    }
    write_report(excep, regs);
    save_snapshot(excep, regs);   // the plugin thread turns this into the report_*_crash/ bundle
    // ... unless the faulting thread IS the plugin thread, which is then the one parked here. Our
    // TLS is libctru's, so the bundle can be written from inside the handler.
    if (s_bundleWriter && (u32)getThreadLocalStorage() == s_selfTls) {
        s_snap.pending = false;
        s_bundleWriter(&s_snap);
    }
    PLGLDR__DisplayErrMessage("DQXI crashed - report saved (see installer app)", s_summary, 0);
    // No svcExitProcess from an exception context: the process is left frozen on this thread
    // and closed from the HOME menu, the path the plugin loader already handles.
    while (1) svcSleepThread(1000000000ULL);
}

static void install_on_tls(u32 tls)
{
    *(vu32 *)(tls + 0x40) = (u32)handler_entry;
    *(vu32 *)(tls + 0x44) = 1;    // aligned SP of the faulting thread
    *(vu32 *)(tls + 0x48) = 1;    // context pushed on that SP, pointers passed in r0/r1
    __dsb();
    __isb();
}

u32 CrashHandler_InstallOnCurrentThread(void)
{
    u32 tls = (u32)getThreadLocalStorage();
    if (s_mainTls == 0) s_mainTls = tls; else s_selfTls = tls;
    install_on_tls(tls);
    return tls;
}

// The main thread's TLS is the first slot of the TLS region. main() normally runs on that
// thread already; when it did not (loader variant), the slot is patched here as well: the three
// exception words of a TLS are unused by the game, so this is harmless.
bool CrashHandler_PrepareFile(void)
{
    Fmt d;
    CrashHandler_InstallOnCurrentThread();   // the plugin thread too
    s_file = 0;
    FsuOpenTruncate(PENDING_FILE, &s_file);
    FmtInit(&d, s_describe, sizeof(s_describe));
    FmtStr(&d, s_selfTls ? "main+self" : "main");
    FmtStr(&d, " (main_tls="); FmtHex32(&d, s_mainTls);
    FmtStr(&d, " self_tls="); FmtHex32(&d, s_selfTls);
    FmtStr(&d, s_file ? " file=open)" : " file=NONE)");
    return s_file != 0;
}

bool CrashHandler_CollectPending(void)
{
    u64 size = 0;
    char stamp[16];
    char path[96];
    Fmt p;

    if (!FsuSize(PENDING_FILE, &size) || size == 0) return false;
    FmtTimeStamp(osGetTime(), stamp);
    FmtInit(&p, path, sizeof(path));
    FmtStr(&p, PLUGIN_REPORTS "/crash_"); FmtStr(&p, stamp); FmtStr(&p, ".txt");
    if (R_FAILED(FsuRename(PENDING_FILE, path))) return false;
    LogPushf(LK_CRASH, "previous session crashed -> %s", path);
    return true;
}

const char *CrashHandler_Describe(void)
{
    return s_describe;
}

void CrashHandler_SetBuildInfo(u32 build, u32 codeIpsCrc)
{
    s_build = build;
    s_codeIpsCrc = codeIpsCrc;
}

