#include <3ds.h>
#include <string.h>
#include <stdio.h>
#include "plgldr.h"
#include "common.h"
#include "log_ring.h"
#include "fs_util.h"
#include "build_fp.h"
#include "bug_bundle.h"
#include "crash_handler.h"
#include "env_check.h"
#include "symbols.h"
#include "overlay.h"
#include "window_dump.h"
#include "memwatch.h"
#include "save_grab.h"
#include "build_tag.h"
#include "memreport.h"

// ============================================================================================
//  DQXI Translation Plugin (.3gx)  [Title 0004000000199200]  -- see plugin/SPEC_PLUGIN_V1.md
//  - Crash handler on the game's main thread: report in reports/plugin/, one line via Rosalina.
//  - Start-up checks of the patched game in memory -> plugin/status.txt.
//  - Breadcrumb ring in RAM, appended to plugin/log.txt only with a report, up to 3 MiB
//    (bug_bundle.h); memory history of the game's heaps in RAM, once a second (memreport.h).
//    Nothing is written to the SD card during play.
//  - SELECT + D-pad Up menu: breadcrumb log, window dump, bundle now (+ latest save), memory.
// ============================================================================================

static Handle       thread;
static u8           stack[STACK_SIZE] ALIGN(8);
static EnvReport    envReport;

// --- menu (drawn by the plugin itself, see overlay.h) ------------------------------------------
enum {
    E_LOG = 0,        // toggle: SD logging on/off
    E_DUMP,           // dump the window state in the tap format (read-only, window_dump.c)
    E_BUNDLE,         // make a ring bundle now
    E_SAVE,           // toggle: the bundle also takes the most recently saved slot (save_grab.h)
    E_MEM,            // free memory now / lowest seen (memreport.h; memwatch.h in the debug build)
    E_COUNT
};

static OverlayItem  menuItems[E_COUNT] = {
    { "Breadcrumb log (SD)",   "Saved with crash/bug reports only, 3 MB cap.",  true,  true,  false },
    { "Dump window state",     "Windows, message, screens: kit/tap format.",     false, false, false },
    { "Write bug bundle",      "bug_<time>/: breadcrumbs + last Luma dump.",    false, false, false },
    { "Bundle: add last save", "Newest slot by save date, into bug_<time>/.",   true,  false, false },
#ifdef DQXI_MEMWATCH
    { "Memory now / lowest",   "Logged twice a second to plugin/mem_*.tsv.",   false, false, false },
#else
    { "Memory now / lowest",   "Kept in RAM, saved with crash/bug reports.",   false, false, false },
#endif
};

// The breadcrumb entry follows the log: once full (3 MiB) it is greyed out with the reason,
// and stays so until the application has sent and emptied plugin/log.txt (next game start).
static void SyncLogItem(void)
{
    if (Bundle_LogFull()) {
        menuItems[E_LOG].state = false;
        menuItems[E_LOG].disabled = true;
        menuItems[E_LOG].hint = "Full (3 MB): send it from the app.";
    }
}

// Last path component of a report directory, for a message line.
static const char *BaseName(const char *path)
{
    const char *slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

// The translation build being played, from the build tag in code.bin (build_tag.h):
// "Translation: EN b42 layerfs test". Read once at boot (BuildTag_Read).
static void BuildInfoLine(char *out, size_t n)
{
    const BuildTag *t = BuildTag_Get();
    char lang[5];
    int i;
    if (t->state != BUILD_TAG_OK) {
        snprintf(out, n, "Translation: %s", t->state == BUILD_TAG_ABSENT ? "no build tag (dev build)" : "invalid build tag");
        return;
    }
    for (i = 0; i < 4 && t->lang[i]; ++i) lang[i] = (t->lang[i] >= 'a' && t->lang[i] <= 'z') ? t->lang[i] - 32 : t->lang[i];
    lang[i] = 0;
    snprintf(out, n, "Translation: %s %s %s%s", lang, t->label, BuildTag_VariantName(t->variant), t->test ? " test" : "");
}

static void RunMenu(void)
{
    char dir[96];
    char title[48];
    char info[48];
    char saveLine[48];
    int choice;

    snprintf(title, sizeof(title), PLUGIN_NAME " %s", PLUGIN_VERSION);
    BuildInfoLine(info, sizeof(info));
    LogPush(LK_INFO, "menu opened");
    SyncLogItem();
    choice = Overlay_Menu(title, info, menuItems, E_COUNT);
    if (!menuItems[E_LOG].disabled)
        Bundle_SetLogEnabled(menuItems[E_LOG].state);
    switch (choice) {
        case E_DUMP:
            Overlay_Status("Window dump", "Scanning memory, a few seconds...");
            if (WindowDump_Write(&envReport, dir, sizeof(dir)))
                Overlay_Message("Window dump written", "reports/plugin/", BaseName(dir));
            else
                Overlay_Message("Window dump FAILED", "Out of memory: see plugin/log.txt", 0);
            Bundle_FlushLog();                  // a report: the breadcrumbs go to the card too
            break;
        case E_BUNDLE:
            Bundle_Make(dir, sizeof(dir));
            if (menuItems[E_SAVE].state) {
                Overlay_Status("Bug bundle", "Copying the last save...");
                SaveGrab_Latest(dir, saveLine, sizeof(saveLine));
                Overlay_Message("Bug bundle written", BaseName(dir), saveLine);
            } else {
                Overlay_Message("Bug bundle written", "reports/plugin/", BaseName(dir));
            }
            break;
        case E_MEM:
#ifdef DQXI_MEMWATCH
            MemWatch_Show();
#else
            MemReport_Show();
#endif
            break;
        default:
            break;
    }
    Overlay_Close();
}

// Rosalina's plugin loader tells the plugin about sleep, HOME and game exit through two words of
// the plugin header, and waits up to 10 s for a reply (file_loader.c: waitForReplyTimeout) before
// closing the game: that wait is the slow "closing software" seen on 2026-09-21. PLGLDR__Status()
// (Luma's own plugin-side library) answers; this callback runs just before the answer.
// Since 0.9.0 the breadcrumbs are NOT written here: exit, HOME and sleep are not reports, and a
// crash never passes through them (the handler writes its own report with the breadcrumbs).
static void OnPluginEvent(s32 event)
{
#ifdef DQXI_MEMWATCH
    if (event == PLG_ABOUT_TO_EXIT || event == PLG_ABOUT_TO_SWAP || event == PLG_SLEEP_ENTRY)
        MemWatch_Flush();
#else
    (void)event;
#endif
}

// Registered with the handler so a fault on the PLUGIN's own thread still produces the bundle:
// that thread cannot come back to the loop below to do it (see crash_handler.h).
static void WriteCrashBundle(const CrashSnapshot *snap)
{
    WindowDump_WriteCrash(&envReport, snap);
    Bundle_FlushLog();
}

static void Boot(void)
{
    LogInit();
    MemReport_Init();                       // RAM history of the heaps, before the handler exists
    FsuInit();
    FsuMkdir(APP_DIR);
    FsuMkdir(PLUGIN_DIR);
    FsuMkdir(REPORTS_DIR);
    FsuMkdir(PLUGIN_REPORTS);
    CrashHandler_CollectPending();          // previous session's report, if any, gets its name
    Bundle_CrashNetOnBoot();                // Luma dumps still get paired (handler may be bypassed)
    Bundle_LogInit();                       // breadcrumb log size, once: full at 3 MiB
    CrashHandler_PrepareFile();             // from here a fault writes a report
    Symbols_Load();
    BuildTag_Read();                        // build tag in code.bin (kit: formats/build_tag.py)
    EnvCheck_Run(&envReport);
    BuildFp_Compute();                      // identity of the installed build, for every dump
    CrashHandler_SetBuildInfo(envReport.build, envReport.codeIpsCrc);
    CrashHandler_SetBundleWriter(WriteCrashBundle);
    EnvCheck_WriteStatus(&envReport, CrashHandler_Describe());
#ifdef DQXI_MEMWATCH
    MemWatch_Init();
#endif
    LogPushf(LK_INFO, "plugin boot " PLUGIN_VERSION ", symbols=%lu, overlay=%d", Symbols_Count(), Overlay_Init());
}

// Our worker thread comes from a raw svcCreateThread, so its libctru ThreadVars (TLS+0) are
// never initialised. libctru's __getreent() svcBreaks on a bad magic, and newlib (snprintf),
// fs and hid all go through it. Seed the block once, before the first library call.
extern struct _reent *_impure_ptr;
static void InitThreadVars(void)
{
    volatile u32 *tv = (volatile u32 *)getThreadLocalStorage();
    tv[0] = 0x21545624;            // THREADVARS_MAGIC
    tv[1] = 0;                     // thread_ptr
    tv[2] = (u32)_impure_ptr;      // reent (global newlib reentrancy)
    tv[3] = 0;                     // tls_tp
    tv[4] = 0;                     // fs_magic (0 = use the global fs session)
}

void ThreadMain(void *arg)
{
    u32 prev = 0;
    u32 pad = 0;
    u32 down = 0;
    u32 ticks = 0;
    const CrashSnapshot *crash = 0;
    (void)arg;

    InitThreadVars();
    Boot();
    PLGLDR__SetEventCallback(OnPluginEvent);
    prev = HID_PAD;

    while (1)
    {
        svcSleepThread(20 * 1000 * 1000);
        ticks++;
        PLGLDR__Status();                               // answers exit/sleep/HOME; exits the thread on game exit

        pad = HID_PAD;
        down = pad & ~prev;
        prev = pad;
        // SELECT alone belongs to the game (and to Rosalina): the menu needs SELECT + Up,
        // fired when the pair is complete and one of the two has just gone down.
        if ((pad & MENU_COMBO) == MENU_COMBO && (down & MENU_COMBO)) {
            RunMenu();
            prev = HID_PAD;
        }

        // A crash parks the faulting thread inside the handler, which leaves a snapshot behind.
        // The game's memory is still mapped, so this thread can write the whole bundle: window
        // state, screens, registers, code and stack. The text report is already on the card.
        crash = CrashHandler_TakeSnapshot();
        if (crash) {
            WindowDump_WriteCrash(&envReport, crash);
            Bundle_FlushLog();
        }

        if ((ticks % 50) == 0) {   // once a second: one sample of the heaps, in RAM only
            MemReport_Tick();
        }
#ifdef DQXI_MEMWATCH
        MemWatch_Tick(ticks);
#endif
    }
}

// crt0 normally provides these; a plugin has no crt0, so define them here.
// __service_ptr == NULL makes libctru's envGetHandle fall back to srvGetServiceHandle (correct
// for a plugin running inside the game process).
void* __service_ptr = NULL;

extern char* fake_heap_start;
extern char* fake_heap_end;
extern u32 __ctru_heap;
extern u32 __ctru_linear_heap;

u32 __ctru_heap_size        = 0;
u32 __ctru_linear_heap_size = 0;

void __system_allocateHeaps(PluginHeader *header)
{
    __ctru_heap_size = header->heapSize;
    __ctru_heap = header->heapVA;
    fake_heap_start = (char *)__ctru_heap;
    fake_heap_end = fake_heap_start + __ctru_heap_size;
}

// Runs on the game's MAIN thread, before the game's own entry point (bootloader.s saves and
// restores every register around this call): the crash handler installed here is in the main
// thread's TLS, and ThreadMain installs it on the plugin thread. A crash on ANOTHER thread of
// the game (sound, loading) does not reach it; that case is left to Luma's own dump, paired
// with a report at the next launch (Bundle_CrashNetOnBoot).
void main(void)
{
    PluginHeader *header = (PluginHeader *)0x07000000;
    if (header->magic != HeaderMagic)
        return;

    __system_allocateHeaps(header);

    srvInit();
    plgLdrInit();
    CrashHandler_InstallOnCurrentThread();

    svcCreateThread(&thread, ThreadMain, 0, (u32 *)(stack + STACK_SIZE), 30, -1);
}
