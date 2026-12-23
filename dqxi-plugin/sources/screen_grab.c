#include <3ds.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "screen_grab.h"
#include "common.h"
#include "fs_util.h"
#include "png_write.h"

// LCD registers, as in overlay.c (CTRComposer platform.inc.c).
#define LCD_TOP     0x10400400
#define LCD_BOT     0x10400500
#define LCD_FBA1    0x68
#define LCD_FBA2    0x6C
#define LCD_FORMAT  0x70
#define LCD_SELECT  0x78
#define LCD_STRIDE  0x90

#define IMG_W       400
#define IMG_H       480

typedef struct { u32 fb, stride, bpp, fmt; } Fb;

static Fb fb_of(u32 base)
{
    Fb f;
    u32 sel = REG32(base + LCD_SELECT) & 1;

    f.fmt = REG32(base + LCD_FORMAT) & 7;
    f.bpp = (f.fmt == 0) ? 4u : (f.fmt == 1) ? 3u : 2u;
    f.stride = REG32(base + LCD_STRIDE);
    f.fb = REG32(base + (sel ? LCD_FBA2 : LCD_FBA1));
    return f;
}

// One pixel of a 3DS framebuffer: columns are scanned bottom-up, hence the y mirror.
static void pixel(const Fb *f, int x, int y, int height, u8 *out)
{
    volatile u8 *px = (volatile u8 *)((f->fb + (u32)x * f->stride
                                       + (u32)(height - 1 - y) * f->bpp) | (1u << 31));
    u16 v;

    if (f->bpp >= 3) {
        out[0] = px[2];
        out[1] = px[1];
        out[2] = px[0];
        return;
    }
    v = *(volatile u16 *)px;
    if (f->fmt == 3) {
        out[0] = (u8)(((v >> 11) & 31) << 3);
        out[1] = (u8)(((v >> 6) & 31) << 3);
        out[2] = (u8)(((v >> 1) & 31) << 3);
    } else if (f->fmt == 4) {
        out[0] = (u8)(((v >> 12) & 15) * 17);
        out[1] = (u8)(((v >> 8) & 15) * 17);
        out[2] = (u8)(((v >> 4) & 15) * 17);
    } else {
        out[0] = (u8)(((v >> 11) & 31) << 3);
        out[1] = (u8)(((v >> 5) & 63) << 2);
        out[2] = (u8)((v & 31) << 3);
    }
}

static void read_top(u8 *img)        // rows 0..239, full width
{
    Fb f = fb_of(LCD_TOP);
    int x, y;

    if (!f.fb) return;
    for (y = 0; y < 240; ++y)
        for (x = 0; x < 400; ++x) pixel(&f, x, y, 240, &img[((u32)y * IMG_W + (u32)x) * 3]);
}

static void read_bottom(u8 *img)     // rows 240.., columns 40..359 (the bottom screen is 320 wide)
{
    Fb f = fb_of(LCD_BOT);
    int x, y;

    if (!f.fb) return;
    for (y = 0; y < 240; ++y)
        for (x = 0; x < 320; ++x)
            pixel(&f, x, y, 240, &img[(((u32)(240 + y)) * IMG_W + 40u + (u32)x) * 3]);
}

bool ScreenGrab_Png(const char *dir, const u8 *topOverride)
{
    u8 *img = (u8 *)calloc(IMG_W * IMG_H, 3);
    u8 *png = 0;
    u32 size = 0;
    char path[160];
    bool ok;

    if (!img) return false;
    if (topOverride) memcpy(img, topOverride, 400 * 240 * 3);
    else read_top(img);
    read_bottom(img);
    ok = Png_EncodeRgb(img, IMG_W, IMG_H, &png, &size);
    free(img);
    if (!ok) return false;
    snprintf(path, sizeof(path), "%s/screen.png", dir);
    ok = R_SUCCEEDED(FsuWrite(path, png, size));
    free(png);
    return ok;
}
