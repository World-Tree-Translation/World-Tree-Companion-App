#pragma once
#include <3ds/types.h>

// Geometry of a LIVE nw::lyt::Pane / TextBox, at the offsets read in the Ghidra project on
// 2026-10-13 (QUESTIONS_GHIDRA_2026-10-13.md Q1 and Q7, PARITY_CONTRACT.md §1). Every value is a
// raw float32 bit pattern: this module reads memory, the writers format.
//
//   +0x3C/+0x40  size              (from the resource's +0x4C)
//   +0x44 (u8)   flags, bit 0 = visible    (lyt_Pane_CalculateMtx 0x537EEC tests it)
//   +0x45 (u8)   own alpha
//   +0x46 (u8)   inherited alpha, recomputed at 0x537F48 -- 0 means nothing is drawn
//   +0x47 (u8)   origin / basePosition     (lyt_Pane_GetVtxPos 0x65D4C4)
//   +0x48..      glbMtx (Mtx34, rows): m00 +0x48, m03 +0x54, m11 +0x5C, m13 +0x64
//   +0xB8/+0xBC  font size, TextBox only   (from the resource's +0x70)
//
// The world matrix is composed by the engine (parent x local), so the parent chain never has to be
// walked for the position. It is only refreshed for a VISIBLE pane: for a hidden one it is stale,
// which is what `visible` is for.

#define PANE_ORIGIN_X(o)  ((u32)(o) & 3u)          // 0 = centre, 1 = left, 2 = right
#define PANE_ORIGIN_Y(o)  (((u32)(o) >> 2) & 3u)   // 0 = centre, 1 = top, 2 = bottom

typedef struct {
    u32  wbits, hbits;        // pane size
    u32  xfbits, yfbits;      // font size (TextBox)
    u32  xbits, ybits;        // world position of the pane's origin (glbMtx m03, m13)
    u32  sxbits, sybits;      // world scale (glbMtx m00, m11)
    u8   origin;
    u8   flags;
    u8   alpha;               // inherited alpha (+0x46)
    bool mtxOk;               // the world matrix was readable
    bool visible;             // bit 0 of +0x44 all the way up the parent chain, and alpha > 0
} PaneGeom;

float PaneGeom_Float(u32 bits);

// Fills every field; a field that cannot be read stays 0 / false. Reads through memscan, so the
// plugin thread only (never the crash handler, which must not touch svcQueryMemory caches).
void PaneGeom_Read(u32 pane, PaneGeom *out);

// Pixel rectangle of the pane on its screen, from the size of its layout (Layout+0x18/+0x1C).
// The layout space has its origin at the CENTRE with y upwards (lyt_Layout_GetLayoutRect
// 0x65DB8C), so x_pixel = x_world + W/2 and y_pixel = H/2 - y_world. False -- and nothing is
// written -- when the matrix is unreadable, when the layout size is unknown, or when the layout
// is NOT screen-sized (width neither 400 nor 320): its half-size is then not a screen's, so the
// pixels would be wrong without saying so. Measuring the real projection of such a layout is the
// open part of Q2 in QUESTIONS_GHIDRA_2026-10-13.md.
bool PaneGeom_ScreenRect(const PaneGeom *g, u32 layoutWbits, u32 layoutHbits,
                         float *x, float *y, float *w, float *h);

// Which screen a layout is drawn on, by its width: 400 = top, 320 = bottom (Q2, hook-free rule).
const char *PaneGeom_ScreenOf(u32 layoutWbits);
