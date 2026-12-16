#include <3ds.h>
#include <string.h>
#include "pane_geom.h"
#include "memscan.h"

#define PANE_PARENT   0x0Cu
#define PANE_WIDTH    0x3Cu
#define PANE_HEIGHT   0x40u
#define PANE_FLAGS    0x44u
#define PANE_ALPHA    0x46u
#define PANE_ORIGIN   0x47u
#define PANE_MTX_M00  0x48u
#define PANE_MTX_M03  0x54u
#define PANE_MTX_M11  0x5Cu
#define PANE_MTX_M13  0x64u
#define TB_XFONT      0xB8u
#define TB_YFONT      0xBCu
#define FLAG_VISIBLE  0x01u
#define PARENT_MAX    40u

float PaneGeom_Float(u32 bits)
{
    float f;

    memcpy(&f, &bits, sizeof(f));
    return f;
}

// A pane is drawn only if every pane from itself up to the root is visible: an invisible parent
// stops CalculateMtx for its whole subtree (0x537F04..0x537F5C).
static bool chain_visible(u32 pane)
{
    u32 depth, p = pane;
    u8 flags = 0;

    for (depth = 0; p && depth < PARENT_MAX; ++depth) {
        if (!MemScan_Read8(p + PANE_FLAGS, &flags)) return false;
        if (!(flags & FLAG_VISIBLE)) return false;
        if (!MemScan_Read32(p + PANE_PARENT, &p)) return true;   // top of the chain
    }
    return true;
}

static u32 read_word(u32 addr)
{
    u32 v = 0;

    return MemScan_Read32(addr, &v) ? v : 0;
}

void PaneGeom_Read(u32 pane, PaneGeom *out)
{
    u32 m00 = 0;

    memset(out, 0, sizeof(*out));
    out->wbits  = read_word(pane + PANE_WIDTH);
    out->hbits  = read_word(pane + PANE_HEIGHT);
    out->xfbits = read_word(pane + TB_XFONT);
    out->yfbits = read_word(pane + TB_YFONT);
    MemScan_Read8(pane + PANE_FLAGS, &out->flags);
    MemScan_Read8(pane + PANE_ALPHA, &out->alpha);
    MemScan_Read8(pane + PANE_ORIGIN, &out->origin);
    out->mtxOk = MemScan_Read32(pane + PANE_MTX_M00, &m00);
    if (out->mtxOk) {
        out->sxbits = m00;
        out->sybits = read_word(pane + PANE_MTX_M11);
        out->xbits  = read_word(pane + PANE_MTX_M03);
        out->ybits  = read_word(pane + PANE_MTX_M13);
    }
    out->visible = out->alpha != 0 && chain_visible(pane);
}

// 400 wide = top screen, 320 = bottom. Any other width is a layout we cannot place: see below.
static bool known_screen_width(float w)
{
    return (w > 399.0f && w < 401.0f) || (w > 319.0f && w < 321.0f);
}

bool PaneGeom_ScreenRect(const PaneGeom *g, u32 layoutWbits, u32 layoutHbits,
                         float *x, float *y, float *w, float *h)
{
    float lw, lh, pw, ph, sx, sy, vx, vy, wx, wy;

    if (!g->mtxOk || layoutWbits == 0 || layoutHbits == 0) return false;
    lw = PaneGeom_Float(layoutWbits);
    // The centred layout space is converted to pixels with the layout's OWN half-size, which only
    // means screen pixels when that layout covers a screen. On console (2026-10-17) the map banner
    // of menu_map_place_3d, whose layout is neither 400 nor 320 wide, came out at y = -104.5: a
    // position no screen has. Rather than publish a wrong rectangle, publish none -- the reader
    // then sees `screen: "unknown"` and no coordinates, which is the truth until Q2 is measured.
    if (!known_screen_width(lw)) return false;
    lh = PaneGeom_Float(layoutHbits);
    pw = PaneGeom_Float(g->wbits);
    ph = PaneGeom_Float(g->hbits);
    sx = PaneGeom_Float(g->sxbits);
    sy = PaneGeom_Float(g->sybits);
    if (lw <= 0.0f || lh <= 0.0f) return false;
    // Local offset from the pane's origin to its TOP-LEFT corner, in the encoding of +0x47.
    vx = (PANE_ORIGIN_X(g->origin) == 1u) ? 0.0f
       : (PANE_ORIGIN_X(g->origin) == 2u) ? -pw : -pw * 0.5f;
    vy = (PANE_ORIGIN_Y(g->origin) == 1u) ? 0.0f
       : (PANE_ORIGIN_Y(g->origin) == 2u) ? ph : ph * 0.5f;
    wx = PaneGeom_Float(g->xbits) + vx * sx;
    wy = PaneGeom_Float(g->ybits) + vy * sy;
    *x = wx + lw * 0.5f;
    *y = lh * 0.5f - wy;
    *w = pw * sx;
    *h = ph * sy;
    return true;
}

const char *PaneGeom_ScreenOf(u32 layoutWbits)
{
    float w = PaneGeom_Float(layoutWbits);

    if (!known_screen_width(w)) return "unknown";
    return (w > 399.0f) ? "top" : "bottom";
}
