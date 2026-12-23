#pragma once

// Those macros are from Luma3DS - https://github.com/AuroraWright/Luma3DS
// {

// For accessing physmem uncached (and directly)
#define PA_PTR(addr)            (void *)((u32)(addr) | 1 << 31)

#ifndef PA_FROM_VA_PTR
#define PA_FROM_VA_PTR(addr)    PA_PTR(svcConvertVAToPA((const void *)(addr), false))
#endif

#define REG32(addr)       (*(vu32 *)(PA_PTR(addr)))
#define HID_PAD           (REG32(0x10146000) ^ 0xFFF)

#define BUTTON_A          (1 << 0)
#define BUTTON_B          (1 << 1)
#define BUTTON_SELECT     (1 << 2)
#define BUTTON_START      (1 << 3)
#define BUTTON_RIGHT      (1 << 4)
#define BUTTON_LEFT       (1 << 5)
#define BUTTON_UP         (1 << 6)
#define BUTTON_DOWN       (1 << 7)
#define BUTTON_R1         (1 << 8)
#define BUTTON_L1         (1 << 9)
#define BUTTON_X          (1 << 10)
#define BUTTON_Y          (1 << 11)

// }

#ifndef ALIGN
#define ALIGN(x)          __attribute__((aligned(x)))
#endif

#define STACK_SIZE        (0x8000)   // vsnprintf with floats + the window dump call chain

// ---- identity -------------------------------------------------------------------------------
#ifdef DQXI_MEMWATCH
#define PLUGIN_VERSION    "0.9.0-mem"     // debug build: memory watch (memwatch.h)
#else
#define PLUGIN_VERSION    "0.9.0"
#endif
#define PLUGIN_NAME       "DQXI Translation Plugin"
#define MENU_COMBO        (BUTTON_SELECT | BUTTON_UP)     // SELECT alone is the game's

// ---- SD layout shared with the installer application (SPEC_PLUGIN_V1.md section 2) -----------
// The plugin never writes outside these two folders.
#define APP_DIR           "/3ds/dqxi-installer"
#define PLUGIN_DIR        APP_DIR "/plugin"
#define REPORTS_DIR       APP_DIR "/reports"
#define PLUGIN_REPORTS    REPORTS_DIR "/plugin"
#define STATUS_FILE       PLUGIN_DIR "/status.txt"
#define LOG_FILE          PLUGIN_DIR "/log.txt"
#define LOG_FILE_MAX      (3u * 1024u * 1024u)   // breadcrumb log cap: logging stops there
#define LAST_DMP_FILE     PLUGIN_DIR "/last_dmp.txt"
#define PENDING_FILE      PLUGIN_DIR "/crash_pending.txt"
#define SYMBOLS_FILE      PLUGIN_DIR "/symbols.tsv"
#define INSTALLED_FILE    APP_DIR "/installed.json"
#define CODE_IPS_FILE     "/luma/titles/0004000000199200/code.ips"

// ---- memory map of the game (exheader read from the NCCH on 2026-09-21) ----------------------
#define GAME_TEXT_LO      0x00100000u
#define GAME_TEXT_END     0x0072403Cu   // real end of .text; padding follows up to 0x725000
#define GAME_TEXT_HI      0x00725000u
#define GAME_RO_END       0x0079AA18u   // real end of .rodata (0x725000 + 0x75A18)
#define GAME_RO_HI        0x0079B000u   // its page end; Luma writes its LayeredFS path here
#define GAME_DATA_HI      0x007C2D24u   // end of .data = START of .bss, NOT the page boundary
#define GAME_BSS_HI       0x008398E4u   // .bss = 0x76BC0 bytes (the CRT zeroes up to here)
#define LUMA_ZONE_LO      0x0072403Cu   // Luma copies its LayeredFS trampoline here (~276 bytes)
#define LUMA_ZONE_HI      0x00724440u   // the kit leaves 1 KiB to the loader
#define KIT_CAVE_LO       0x00724440u   // kit code cave (formats/cave.py)
#define KIT_CAVE_HI       0x00725000u
#define KIT_SCRATCH_LO    0x008398E4u   // kit data scratch, written at runtime: the free tail of
#define KIT_SCRATCH_HI    0x0083A000u   // the LAST .bss page (1820 bytes, formats/cave.py)
#define GAME_HEAP_LO      0x08000000u
#define GAME_HEAP_HI      0x10000000u
#define GAME_LINEAR_LO    0x30000000u
#define GAME_LINEAR_HI    0x40000000u
#define FS_TRY_OPEN_FILE  0x00504DECu   // fsTryOpenFile: Luma replaces its first word by a branch
