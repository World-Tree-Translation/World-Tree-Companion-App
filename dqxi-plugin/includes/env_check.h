#pragma once
#include <3ds/types.h>

// Start-up checks of the patched game as it really is in memory, written to plugin/status.txt
// (SPEC_PLUGIN_V1.md section 2.1). Runs on the plugin thread, once, before the game shows anything.

typedef struct {
    u32  build;          // from installed.json, 0 when unknown
    u32  codeIpsCrc;     // CRC32 of /luma/titles/<TID>/code.ips, 0 when absent
    u32  lumaZoneCrc;    // CRC32 of 0x72403C..0x724440
    u32  caveCrc;        // CRC32 of 0x724440..0x725000
    u32  permText, permCave, permScratch, permBss;   // MEMPERM_* bits
    bool scratchZero;
    bool layeredFs;      // first word of fsTryOpenFile is a branch into the Luma zone
    u32  hookWord;       // that first word
    bool ok;
} EnvReport;

void EnvCheck_Run(EnvReport *out);
void EnvCheck_WriteStatus(const EnvReport *report, const char *handlerText);
