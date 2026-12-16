#include <3ds.h>
#include <stdlib.h>
#include <string.h>
#include "overlay.h"
#include "csvc.h"
#include "common.h"
#include "luma_font.h"

// ---- screen geometry and LCD registers (CTRComposer platform.inc.c) -------------------------
#define LCD_TOP     0x10400400
#define LCD_FBA1    0x68
#define LCD_FBA2    0x6C
#define LCD_FORMAT  0x70
#define LCD_SELECT  0x78
#define LCD_STRIDE  0x90
#define TOP_W       400
#define TOP_H       240

#define WIN_X   40
#define WIN_Y   30
#define WIN_W   320
#define WIN_H   180
#define ROW_H   14
#define TEXT_RIGHT      (WIN_X + WIN_W - 10)   // text stops here, inside the window frame
#define TEXT_MAX_CHARS  48                     // (TEXT_RIGHT - WIN_X - 10) / (FONT_WIDTH + 1) + 1

#define AR_DIRS  (BUTTON_UP | BUTTON_DOWN | BUTTON_LEFT | BUTTON_RIGHT)
#define AR_DELAY 20      // frames a direction is held before auto-repeat (~320 ms at 16 ms/frame)
#define AR_RATE  4       // then one step every 4 frames (~65 ms)
#define ALL_KEYS 0xFFF

typedef struct { u32 fb; u32 stride; u32 bpp; u32 fmt; } FbInfo;

static u8  *s_compose;    // RGB888, row-major, TOP_W x TOP_H
static u8  *s_backdrop;   // the game's frame, dimmed, captured when the menu opens
static u8  *s_gameTop;    // the same frame, untouched (window dump screenshot)
static u32  s_selSaved;
static bool s_open;

// ---- game pause (CTRComposer menu_loop.inc.c) -------------------------------------------------
// Threads whose TLS does not start with libctru's THREADVARS_MAGIC belong to the game: they are
// paused. The plugin thread seeded that magic in InitThreadVars().
#define THREADVARS_MAGIC 0x21545624
static bool ThreadPredicate(void *thread_)
{
    u32   tls     = *(volatile u32 *)((u8 *)thread_ + 0x94);
    void *current = *(void **)0xFFFF9000;
    if (current != thread_ && *(volatile u32 *)tls != THREADVARS_MAGIC) return true;
    return false;
}
static void PauseGame(void)  { svcControlProcess(CUR_PROCESS_HANDLE, PROCESSOP_SCHEDULE_THREADS, 1, (u32)ThreadPredicate); }
static void ResumeGame(void) { svcControlProcess(CUR_PROCESS_HANDLE, PROCESSOP_SCHEDULE_THREADS, 0, (u32)ThreadPredicate); }

// ---- framebuffer (CTRComposer render.inc.c) ---------------------------------------------------
static FbInfo GetFb(int hidden)
{
    u32 fmt = REG32(LCD_TOP + LCD_FORMAT) & 7;
    u32 sel = REG32(LCD_TOP + LCD_SELECT) & 1;
    FbInfo f;
    f.fmt    = fmt;
    f.bpp    = (fmt == 0) ? 4u : (fmt == 1) ? 3u : 2u;
    f.stride = REG32(LCD_TOP + LCD_STRIDE);
    if (hidden) f.fb = REG32(LCD_TOP + (sel ? LCD_FBA1 : LCD_FBA2));
    else        f.fb = REG32(LCD_TOP + (sel ? LCD_FBA2 : LCD_FBA1));
    return f;
}

static inline u8 *CPix(u8 *buf, int x, int y) { return &buf[(y * TOP_W + x) * 3]; }

static void WritePx(const FbInfo *f, int x, int y, const u8 *p)
{
    volatile u8 *px = (volatile u8 *)((f->fb + (u32)x * f->stride + (u32)(TOP_H - 1 - y) * f->bpp) | (1u << 31));
    u16 v;
    if (f->bpp >= 3) { px[0] = p[2]; px[1] = p[1]; px[2] = p[0]; if (f->bpp == 4) px[3] = 0xFF; return; }
    if (f->fmt == 3)      v = (u16)(((p[0] >> 3) << 11) | ((p[1] >> 3) << 6) | ((p[2] >> 3) << 1) | 1);
    else if (f->fmt == 4) v = (u16)(((p[0] >> 4) << 12) | ((p[1] >> 4) << 8) | ((p[2] >> 4) << 4) | 0xF);
    else                  v = (u16)(((p[0] >> 3) << 11) | ((p[1] >> 2) << 5) | (p[2] >> 3));
    *(volatile u16 *)px = v;
}

static void ReadPx(const FbInfo *f, int x, int y, u8 *p)
{
    volatile u8 *px = (volatile u8 *)((f->fb + (u32)x * f->stride + (u32)(TOP_H - 1 - y) * f->bpp) | (1u << 31));
    u16 v;
    if (f->bpp >= 3) { p[0] = px[2]; p[1] = px[1]; p[2] = px[0]; return; }
    v = *(volatile u16 *)px;
    if (f->fmt == 3)      { p[0] = (u8)(((v >> 11) & 31) << 3); p[1] = (u8)(((v >> 6) & 31) << 3); p[2] = (u8)(((v >> 1) & 31) << 3); }
    else if (f->fmt == 4) { p[0] = (u8)(((v >> 12) & 15) * 17); p[1] = (u8)(((v >> 8) & 15) * 17); p[2] = (u8)(((v >> 4) & 15) * 17); }
    else                  { p[0] = (u8)(((v >> 11) & 31) << 3); p[1] = (u8)(((v >> 5) & 63) << 2); p[2] = (u8)((v & 31) << 3); }
}

// Writes the hidden buffer, then shows it. Called twice per frame so both buffers hold the frame.
static void Present(void)
{
    u32 sel = REG32(LCD_TOP + LCD_SELECT) & 1;
    FbInfo f = GetFb(1);
    int x, y;
    if (!f.fb) return;
    for (x = 0; x < TOP_W; ++x)
        for (y = 0; y < TOP_H; ++y)
            WritePx(&f, x, y, CPix(s_compose, x, y));
    REG32(LCD_TOP + LCD_SELECT) = sel ^ 1;
}

static void CaptureBackdrop(void)
{
    FbInfo f = GetFb(0);
    int x, y;
    u8 *p;
    if (!f.fb) { memset(s_backdrop, 0, TOP_W * TOP_H * 3); memset(s_gameTop, 0, TOP_W * TOP_H * 3); return; }
    for (y = 0; y < TOP_H; ++y)
        for (x = 0; x < TOP_W; ++x) {
            ReadPx(&f, x, y, CPix(s_gameTop, x, y));
            p = CPix(s_backdrop, x, y);
            p[0] = CPix(s_gameTop, x, y)[0] >> 2;   // dim the game behind the window
            p[1] = CPix(s_gameTop, x, y)[1] >> 2;
            p[2] = CPix(s_gameTop, x, y)[2] >> 2;
        }
}

// ---- drawing ----------------------------------------------------------------------------------
static void Fill(int x0, int y0, int w, int h, u8 r, u8 g, u8 b)
{
    int x, y;
    u8 *p;
    for (y = y0; y < y0 + h && y < TOP_H; ++y)
        for (x = x0; x < x0 + w && x < TOP_W; ++x) {
            if (x < 0 || y < 0) continue;
            p = CPix(s_compose, x, y);
            p[0] = r; p[1] = g; p[2] = b;
        }
}

// Every line of this menu belongs inside the window, so the text is clipped at TEXT_RIGHT and
// not at the screen edge: a long line used to run over the window frame and onto the game image.
// What does not fit ends with "..." -- a cut line must look cut, never like a finished sentence.
static void Text(int x, int y, const char *s, u8 r, u8 g, u8 b)
{
    int dx, dy, fit, i;
    const unsigned char *glyph;
    u8 *p;
    char cut[TEXT_MAX_CHARS + 1];

    fit = (TEXT_RIGHT - x - FONT_WIDTH) / (FONT_WIDTH + 1) + 1;
    if (fit < 1) return;
    if (fit > TEXT_MAX_CHARS) fit = TEXT_MAX_CHARS;
    if ((int)strlen(s) > fit) {
        for (i = 0; i < fit - 3; ++i) cut[i] = s[i];
        for (; i < fit; ++i) cut[i] = '.';
        cut[fit] = 0;
        s = cut;
    }
    for (; *s && x + FONT_WIDTH <= TOP_W; ++s, x += FONT_WIDTH + 1) {
        glyph = &font[(unsigned char)*s * FONT_HEIGHT];
        for (dy = 0; dy < FONT_HEIGHT; ++dy)
            for (dx = 0; dx < FONT_WIDTH; ++dx)
                if (glyph[dy] & (0x80 >> dx)) {
                    if (y + dy < 0 || y + dy >= TOP_H) continue;
                    p = CPix(s_compose, x + dx, y + dy);
                    p[0] = r; p[1] = g; p[2] = b;
                }
    }
}

static void DrawWindow(const char *title)
{
    memcpy(s_compose, s_backdrop, TOP_W * TOP_H * 3);
    Fill(WIN_X, WIN_Y, WIN_W, WIN_H, 16, 24, 72);                    // DQ-style blue window
    Fill(WIN_X, WIN_Y, WIN_W, 2, 240, 240, 240);
    Fill(WIN_X, WIN_Y + WIN_H - 2, WIN_W, 2, 240, 240, 240);
    Fill(WIN_X, WIN_Y, 2, WIN_H, 240, 240, 240);
    Fill(WIN_X + WIN_W - 2, WIN_Y, 2, WIN_H, 240, 240, 240);
    Text(WIN_X + 10, WIN_Y + 8, title, 255, 214, 90);
    Fill(WIN_X + 10, WIN_Y + 21, WIN_W - 20, 1, 255, 214, 90);
}

// ---- input (CTRComposer input.inc.c) ----------------------------------------------------------
// Waits (at most ~2 s) for the given buttons to be released, so a held A/B/SELECT is not seen
// by the game when it resumes.
static void DrainButtons(u32 mask)
{
    int i;
    for (i = 0; i < 125 && (HID_PAD & mask); ++i)
        svcSleepThread(16 * 1000 * 1000);
}

// Edge detection on every button; the D-pad alone auto-repeats after AR_DELAY frames.
static u32 ReadDown(u32 *prev, int *hold)
{
    u32 pad = HID_PAD;
    u32 down = pad & ~*prev;
    u32 dir = pad & AR_DIRS;
    if (dir && dir == (*prev & AR_DIRS)) {
        if (++(*hold) >= AR_DELAY && ((*hold - AR_DELAY) % AR_RATE) == 0) down |= dir;
    } else {
        *hold = 0;
    }
    *prev = pad;
    return down;
}

// ---- public API -------------------------------------------------------------------------------
bool Overlay_Init(void)
{
    if (s_compose) return true;
    s_compose = (u8 *)malloc(TOP_W * TOP_H * 3);
    s_backdrop = (u8 *)malloc(TOP_W * TOP_H * 3);
    s_gameTop = (u8 *)malloc(TOP_W * TOP_H * 3);
    if (!s_compose || !s_backdrop || !s_gameTop) {
        free(s_compose); free(s_backdrop); free(s_gameTop);
        s_compose = s_backdrop = s_gameTop = 0;
        return false;
    }
    return true;
}

static void Open(void)
{
    if (s_open) return;
    PauseGame();
    s_selSaved = REG32(LCD_TOP + LCD_SELECT) & 1;
    CaptureBackdrop();
    s_open = true;
}

void Overlay_Close(void)
{
    if (!s_open) return;
    DrainButtons(ALL_KEYS);
    REG32(LCD_TOP + LCD_SELECT) = s_selSaved;   // the LCD scans the game's buffer again
    ResumeGame();
    s_open = false;
}

int Overlay_Menu(const char *title, const char *info, OverlayItem *items, int count)
{
    int cursor = 0;
    int hold = 0;
    int i;
    int y;
    bool redraw = true;
    u32 prev;
    u32 down;
    char line[48];

    if (!Overlay_Init()) return -1;
    Open();
    DrainButtons(MENU_COMBO);      // the combo that opened the menu is still held
    prev = HID_PAD;
    while (1) {
        if (redraw) {
            DrawWindow(title);
            for (i = 0; i < count && i < OVERLAY_MAX_ITEMS; ++i) {
                y = WIN_Y + 30 + i * ROW_H;
                if (i == cursor) Fill(WIN_X + 6, y - 2, WIN_W - 12, ROW_H, 48, 64, 140);
                if (items[i].isToggle) {
                    line[0] = '['; line[1] = items[i].disabled ? '-' : (items[i].state ? 'x' : ' ');
                    line[2] = ']'; line[3] = ' ';
                    strncpy(line + 4, items[i].label, sizeof(line) - 5);
                } else {
                    strncpy(line, items[i].label, sizeof(line) - 1);
                }
                line[sizeof(line) - 1] = 0;
                if (items[i].disabled) Text(WIN_X + 22, y, line, 130, 130, 150);
                else Text(WIN_X + 22, y, line, 255, 255, 255);
                if (i == cursor) Text(WIN_X + 10, y, ">", 255, 214, 90);
            }
            // info line above the hint, only where it cannot cover a menu row
            if (info && 30 + count * ROW_H <= WIN_H - 50)
                Text(WIN_X + 10, WIN_Y + WIN_H - 50, info, 150, 200, 150);
            if (items[cursor].hint) Text(WIN_X + 10, WIN_Y + WIN_H - 34, items[cursor].hint, 180, 190, 220);
            Text(WIN_X + 10, WIN_Y + WIN_H - 18, "A: select   B: back to the game", 180, 190, 220);
            Present(); Present();
            redraw = false;
        }
        svcSleepThread(16 * 1000 * 1000);
        down = ReadDown(&prev, &hold);
        if (down & BUTTON_DOWN) { cursor = (cursor + 1) % count; redraw = true; }
        if (down & BUTTON_UP)   { cursor = (cursor + count - 1) % count; redraw = true; }
        if (down & (BUTTON_B | BUTTON_SELECT)) return -1;
        if (down & BUTTON_A) {
            if (items[cursor].disabled) continue;
            if (items[cursor].isToggle) { items[cursor].state = !items[cursor].state; redraw = true; }
            else return cursor;
        }
    }
}

void Overlay_Lines(const char *title, const char *const *lines, int count)
{
    u32 prev;
    int hold = 0;
    int i;
    if (!s_compose || !s_open) return;
    DrawWindow(title);
    for (i = 0; i < count && i < OVERLAY_MAX_LINES; ++i)
        if (lines[i]) Text(WIN_X + 10, WIN_Y + 28 + i * ROW_H, lines[i], 255, 255, 255);
    Text(WIN_X + 10, WIN_Y + WIN_H - 18, "A/B: continue", 180, 190, 220);
    Present(); Present();
    DrainButtons(BUTTON_A);
    prev = HID_PAD;
    while (!(ReadDown(&prev, &hold) & (BUTTON_A | BUTTON_B)))
        svcSleepThread(16 * 1000 * 1000);
}

const u8 *Overlay_GameTop(void)
{
    return s_open ? s_gameTop : 0;
}

void Overlay_Status(const char *title, const char *line)
{
    if (!s_compose || !s_open) return;
    DrawWindow(title);
    if (line) Text(WIN_X + 10, WIN_Y + 40, line, 255, 255, 255);
    Present(); Present();
}

void Overlay_Message(const char *title, const char *line1, const char *line2)
{
    u32 prev;
    int hold = 0;
    if (!s_compose || !s_open) return;
    DrawWindow(title);
    if (line1) Text(WIN_X + 10, WIN_Y + 40, line1, 255, 255, 255);
    if (line2) Text(WIN_X + 10, WIN_Y + 56, line2, 255, 255, 255);
    Text(WIN_X + 10, WIN_Y + WIN_H - 18, "A/B: continue", 180, 190, 220);
    Present(); Present();
    DrainButtons(BUTTON_A);
    prev = HID_PAD;
    while (!(ReadDown(&prev, &hold) & (BUTTON_A | BUTTON_B)))
        svcSleepThread(16 * 1000 * 1000);
}
