#pragma once
#include <3ds/types.h>

// UTF-16 game text read from the game's memory, normalised exactly as the Azahar tap does
// (menu_tap.cpp DecodeUtf16), so a console capture and an emulator capture carry the same string:
// furigana readings dropped (0x01 .. 0x03), 0x04 <id> -> "{VAR:XX}", CR/LF -> "<BR>", any other
// control -> "<0xNN>". Returns the number of bytes written, NUL-terminated and truncated to
// outSize. Reads through memscan, so an unmapped page ends the string instead of faulting.
u32 Utf16_Decode(u32 ptr, u32 maxUnits, char *out, u32 outSize);
