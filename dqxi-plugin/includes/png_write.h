#pragma once
#include <3ds/types.h>

// Minimal PNG encoder: 8-bit RGB, one "stored" (uncompressed) deflate stream, no library.
// Returns a malloc'd file image in *out (caller frees) and its size, or false if out of memory.
// Plugin thread only (uses malloc).
bool Png_EncodeRgb(const u8 *rgb, u32 width, u32 height, u8 **out, u32 *outSize);
