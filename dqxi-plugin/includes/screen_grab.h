#pragma once
#include <3ds/types.h>

// screen.png of a dump: the top screen above the bottom one, 400x480 RGB, the same picture the
// Azahar bundles carry.
//
// `topOverride` is the undimmed game frame the overlay captured before drawing the menu; pass it
// for a menu dump, where the live top buffer holds the menu itself. Pass 0 on a crash: there was
// no menu, so the live framebuffer is what the player saw.
//
// Plugin thread only (it allocates). Returns false when the image could not be written.
bool ScreenGrab_Png(const char *dir, const u8 *topOverride);
