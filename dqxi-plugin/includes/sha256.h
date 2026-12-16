#pragma once
#include <3ds/types.h>

// SHA-256, needed because the kit identifies a translation build by SHA-256 (see
// PARITY_CONTRACT.md §3): the Azahar tap writes one in its session header, so the plugin must be
// able to write the same one. No library on the 3DS side provides it.

#define SHA256_HEX_SIZE 65          // 64 characters + NUL

typedef struct {
    u32 h[8];
    u64 bits;
    u8  block[64];
    u32 fill;
} Sha256;

void Sha256_Init(Sha256 *c);
void Sha256_Update(Sha256 *c, const void *data, u32 len);

// Writes SHA256_HEX_SIZE bytes of lowercase hexadecimal.
void Sha256_FinalHex(Sha256 *c, char *hexOut);
