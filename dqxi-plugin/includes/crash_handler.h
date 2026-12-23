#pragma once
#include <3ds/types.h>

// User-mode exception handler installed on the game's main thread (TLS +0x40/+0x44/+0x48).
// Luma3DS defers to it for every thread of the process (k11_extension isExceptionFatal: the
// main thread's handler is the fallback). On a fault it writes the crash report into a file that
// was PRE-OPENED at boot, shows one line through Rosalina, and exits the process.
//
// Everything reachable from the handler avoids newlib and the heap: the faulting thread is a game
// thread whose TLS is not libctru's, so printf/malloc would misbehave there.

// What the handler saw, copied into static storage so the PLUGIN THREAD can write the full
// report_<stamp>_crash/ bundle afterwards (report.json, window_raw.txt, screen.png, journal).
// The handler itself cannot: that work needs the heap, vsnprintf and a heap scan, none of which
// is safe on the faulting game thread. The game's memory is intact while the faulting thread
// sleeps, so the bundle describes the windows as they were when it died — the information the
// Azahar tap already writes on a crash (PARITY_CONTRACT.md §4).
typedef struct {
    bool  pending;
    u32   regs[16];              // r0..r12, sp, lr, pc
    u32   cpsr, far, fsr;
    u32   fpexc, fpinst, fpinst2;
    char  stamp[16];             // "AAAAMMJJ_HHMMSS", names the bundle folder
    const char *type;            // "data_abort", "prefetch_abort", "undefined", "vfp"
    const char *zonePc;
    const char *zoneFar;
    const char *symbolPc;        // "" when unknown
    const char *symbolFar;
    const char *summary;         // the one-sentence summary, same text Rosalina showed
} CrashSnapshot;

// Plugin thread: returns the snapshot once after a crash, then clears the flag. NULL otherwise.
const CrashSnapshot *CrashHandler_TakeSnapshot(void);

// Writes the bundle for a snapshot. Registered by main so that crash_handler does not have to
// know about window_dump.
typedef void (*CrashBundleWriter)(const CrashSnapshot *snap);

// When the faulting thread is the PLUGIN's own thread (a bug in the plugin), nobody is left to pick the snapshot up: that thread is the one parked in the
// handler. There, and only there, the handler calls this writer itself — its TLS is libctru's, so
// the heap and vsnprintf are usable. The text report is always written first, so a failure here
// costs the bundle, not the report.
void CrashHandler_SetBundleWriter(CrashBundleWriter fn);

// Called on the main thread, inside main(): records that thread's TLS and installs the handler on
// it. Returns the TLS address used.
u32  CrashHandler_InstallOnCurrentThread(void);

// Plugin thread: opens the pending report file (truncated) so the handler only has to write.
// Also installs the handler on the calling thread. Returns false if the file cannot be opened
// (the handler then still runes but writes nothing).
bool CrashHandler_PrepareFile(void);

// Plugin thread, at boot BEFORE PrepareFile(): if the previous session left a non-empty pending
// report, rename it to reports/plugin/crash_<stamp>.txt. Returns true if one was found.
bool CrashHandler_CollectPending(void);

// Text describing how the handler was installed, for status.txt ("main+self (tls=...)").
const char *CrashHandler_Describe(void);

// Set once installed.json / code.ips were inspected, so the report can name the build.
void CrashHandler_SetBuildInfo(u32 build, u32 codeIpsCrc);
