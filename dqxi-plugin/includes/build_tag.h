#pragma once
#include <3ds/types.h>

// Build tag written into code.bin by the translation kit when it packages a build
// (dqxikit/formats/build_tag.py): which build, which language, which variant ("layerfs" for the
// LayerPatches package, "cia" for the CIA patch), and the build's fingerprint in the shape the kit
// computes (captures.build_fingerprint). The build leaves the slot zero; a development build
// deployed to Azahar has no tag.
//
// Slot: the last BUILD_TAG_LEN bytes of the .rodata tail page, VA 0x79AF98..0x79B000, read-only at
// run time, never read by the game. 104 bytes, little-endian:
//   0 "DQXIBLD1"   8 format(1)   9 variant(1 layerfs, 2 cia)   10 flags(bit 0 test, bit 1 version)   11 0
//   12 u32 build   16 lang[4]   20 u32 romfs files   24 u32 romfs bytes   28 u32 code.ips size
//   32 romfs list_sha256[32]   64 code.ips sha256[32]   96 u32 0   100 u32 crc32(bytes 0..100)

#define BUILD_TAG_VA        0x0079AF98u
#define BUILD_TAG_LEN       104u

typedef enum {
    BUILD_TAG_ABSENT = 0,    // slot all zero (development build) or not readable
    BUILD_TAG_OK,
    BUILD_TAG_INVALID,       // something is there but it is not a tag this plugin knows
} BuildTagState;

typedef struct {
    BuildTagState state;
    char lang[5];
    u32  build;              // raw number; with flag bit 1: major << 16 | minor
    u8   variant;            // 1 layerfs, 2 cia
    bool test;
    bool version;            // flag bit 1: public version numbering ("v1", "v1.2")
    char label[16];          // "b42", "v1" or "v1.2": what every report prints
    u32  romfsFiles, romfsBytes, codeSize;
    char listSha[65];        // lowercase hex, NUL-terminated
    char codeSha[65];
} BuildTag;

// Pure parser (no 3DS call): raw = BUILD_TAG_LEN bytes. Host-tested against the kit's encoder.
BuildTagState BuildTag_Parse(const u8 *raw, BuildTag *out);

// "layerfs", "cia" or "?".
const char *BuildTag_VariantName(u8 variant);

#ifndef BUILD_TAG_HOST
// Reads the slot from the game's memory once (plugin thread), after a permission check.
void BuildTag_Read(void);
// Never NULL; state ABSENT until BuildTag_Read has run.
const BuildTag *BuildTag_Get(void);
#endif
