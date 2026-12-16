#pragma once
#include <3ds/types.h>

// The plugin's own on-screen menu, drawn into the top-screen framebuffer while the game's threads
// are paused. Technique and constants taken from CTRComposer (MIT, validated on hardware):
// PROCESSOP_SCHEDULE_THREADS pause with its thread predicate, hidden-buffer write + LCD select flip,
// select restored on exit, D-pad auto-repeat after 20 frames then every 4, buttons drained
// (capped) before the game resumes. Rosalina's plg:ldr menu is not used: its D-pad repeat is too
// fast and made the cursor overshoot onto dangerous entries (two kernel panics, 2026-09-22).
// Font: Rosalina's 6x10 bitmap (Luma3DS, GPLv3).

#define OVERLAY_MAX_ITEMS 8

typedef struct {
    const char *label;
    const char *hint;
    bool        isToggle;   // toggles show [x]; others run when A is pressed
    bool        state;
    bool        disabled;   // greyed out, shown as [-]: A does nothing, the hint says why
} OverlayItem;

bool Overlay_Init(void);                 // allocates the compose buffers once; false if no memory

// Pauses the game, shows the menu, returns the index activated with A, or -1 on B/SELECT.
// Toggle entries flip their `state` and stay in the menu. The game stays paused until
// Overlay_Close(), so a message can follow the choice without the game moving in between.
// `info` (may be NULL): one dim line above the hint, e.g. the translation build being played.
int  Overlay_Menu(const char *title, const char *info, OverlayItem *items, int count);

// A two-line message; returns once A or B is pressed. Must be called between Overlay_Menu and
// Overlay_Close (the game is still paused).
void Overlay_Message(const char *title, const char *line1, const char *line2);

// A page of up to OVERLAY_MAX_LINES lines (48 characters each); returns on A or B. Menu must be open.
#define OVERLAY_MAX_LINES 9
void Overlay_Lines(const char *title, const char *const *lines, int count);

// Shows a one-line status (no wait), e.g. while a long dump runs. Menu must be open.
void Overlay_Status(const char *title, const char *line);

// The top-screen game frame captured when the menu opened (RGB888, 400x240, row-major), before
// anything was drawn over it; NULL when the menu is not open.
const u8 *Overlay_GameTop(void);

// Gives the screen back and resumes the game (after the held buttons are released).
void Overlay_Close(void);
