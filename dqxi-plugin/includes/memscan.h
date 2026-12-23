#pragma once
#include <3ds/types.h>
#include "pane_geom.h"

// Read-only inspection of the game's memory from the plugin thread (never from the crash
// handler: it allocates). Every read is checked with svcQueryMemory, with a cache of the last
// readable block; an address that is not mapped readable yields "absent", never a fault.
//
// The archive / layout discovery ports the Azahar DQXI tap (menu_tap.cpp: NoteArchiveFrom,
// BflytRanges, RootSize, ScanLiveLayoutsFromRanges) to a hook-free form: archives are found by
// scanning the heap for SARC headers instead of being learnt from hooked layout objects.

#define MEMSCAN_MAX_ARCS     128
#define MEMSCAN_MAX_RANGES   2048
#define MEMSCAN_MAX_LAYOUTS  256
#define MEMSCAN_NAME_MAX     48
#define MEMSCAN_MAX_TEXTS    1024
#define MEMSCAN_TEXT_POOL    (192 * 1024)
#define MEMSCAN_TEXT_UNITS   256

typedef struct {
    u32 base, fileSize, dataOff, count, sfat, sfnt;
    u32 bflytCount;
} MsArchive;

typedef struct {
    u32  lo, hi;                 // the .bflyt bytes inside its archive
    u32  wbits, hbits;           // root pane size, raw float32 bits
    u32  arcFiles, arcBytes;
    char name[MEMSCAN_NAME_MAX]; // layout name (file name without directory and ".bflyt")
} MsRange;

typedef struct {
    u32  addr;                   // layout object; its name slot is addr + 0x20
    u32  wbits, hbits;
    u32  arcFiles, arcBytes;
    char name[MEMSCAN_NAME_MAX];
} MsLayout;

// A nw::lyt::TextBox pane found in the heap (vtable 0x781554). The Ghidra reading of 2026-10-13
// proved this scan complete: `lyt_Layout_BuildPaneObj` is the ONLY caller of the TextBox
// constructor, no other vtable reuses its methods, and every glyph the engine lays out goes
// through this class (QUESTIONS_GHIDRA_2026-10-13.md Q4). Offsets: name char[0x19] at +0x80,
// parent pane at +0x0C, UTF-16 buffer pointer at +0xA4, length in characters (u16) at +0xCE. The
// owning layout is the first ancestor that is the root pane (+0x10) of a live layout object; a
// Parts pane is the root of its part.
//
// Size, font size, position, origin and visibility come from pane_geom.h, which documents each
// offset and the instruction that proves it. The owning layout's size is kept here so a writer can
// turn the world matrix into a pixel rectangle without looking the layout up again.
typedef struct {
    u32  obj;
    u32  layout;                 // owning layout object, 0 when none was found
    const char *layoutName;      // points into the layout table, "" when none
    char pane[0x1A];
    u32  textOff;                // UTF-8 text in MsResult.textPool
    PaneGeom geom;
    u32  layoutWbits, layoutHbits;   // owning layout size (Layout+0x18/+0x1C), 0 when unknown
    u32  arcFiles, arcBytes;     // archive identity of the owning layout ("files:bytes")
} MsText;

typedef struct {
    MsArchive *arcs;   u32 arcCount;
    MsRange   *ranges; u32 rangeCount;
    MsLayout  *layouts; u32 layoutCount;
    MsText    *texts;   u32 textCount;
    char      *textPool; u32 textPoolUsed;
    u32 bytesScanned;
    u32 regionsScanned;
} MsResult;

void MemScan_Reset(void);                        // forget the cached block (call before a dump)
bool MemScan_Read32(u32 addr, u32 *out);
bool MemScan_Read16(u32 addr, u16 *out);
bool MemScan_Read8(u32 addr, u8 *out);
bool MemScan_Plausible(u32 v);                  // 0x00100000 <= v < 0x40000000 (tap PlausiblePointer)

// Printable ASCII string at addr (stops at NUL); empty when unmapped or non-printable (tap ReadName).
void MemScan_ReadName(u32 addr, u32 max, char *out, u32 outSize);
// Layout name through the pointer at obj+0x20 (tap NameAtSlot).
void MemScan_NameAtSlot(u32 obj, char *out, u32 outSize);

// Allocates the tables; MemScan_Free releases them. False if out of memory.
bool MemScan_Run(MsResult *r);
void MemScan_Free(MsResult *r);
