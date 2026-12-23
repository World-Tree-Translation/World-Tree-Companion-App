#include <3ds.h>
#include <string.h>
#include "sha256.h"

static const u32 K[64] = {
    0x428A2F98u, 0x71374491u, 0xB5C0FBCFu, 0xE9B5DBA5u, 0x3956C25Bu, 0x59F111F1u, 0x923F82A4u,
    0xAB1C5ED5u, 0xD807AA98u, 0x12835B01u, 0x243185BEu, 0x550C7DC3u, 0x72BE5D74u, 0x80DEB1FEu,
    0x9BDC06A7u, 0xC19BF174u, 0xE49B69C1u, 0xEFBE4786u, 0x0FC19DC6u, 0x240CA1CCu, 0x2DE92C6Fu,
    0x4A7484AAu, 0x5CB0A9DCu, 0x76F988DAu, 0x983E5152u, 0xA831C66Du, 0xB00327C8u, 0xBF597FC7u,
    0xC6E00BF3u, 0xD5A79147u, 0x06CA6351u, 0x14292967u, 0x27B70A85u, 0x2E1B2138u, 0x4D2C6DFCu,
    0x53380D13u, 0x650A7354u, 0x766A0ABBu, 0x81C2C92Eu, 0x92722C85u, 0xA2BFE8A1u, 0xA81A664Bu,
    0xC24B8B70u, 0xC76C51A3u, 0xD192E819u, 0xD6990624u, 0xF40E3585u, 0x106AA070u, 0x19A4C116u,
    0x1E376C08u, 0x2748774Cu, 0x34B0BCB5u, 0x391C0CB3u, 0x4ED8AA4Au, 0x5B9CCA4Fu, 0x682E6FF3u,
    0x748F82EEu, 0x78A5636Fu, 0x84C87814u, 0x8CC70208u, 0x90BEFFFAu, 0xA4506CEBu, 0xBEF9A3F7u,
    0xC67178F2u,
};

static u32 ror(u32 v, u32 n)
{
    return (v >> n) | (v << (32 - n));
}

static void compress(Sha256 *c, const u8 *p)
{
    u32 w[64];
    u32 a, b, cc, d, e, f, g, h, t1, t2, i;

    for (i = 0; i < 16; i++)
        w[i] = ((u32)p[i * 4] << 24) | ((u32)p[i * 4 + 1] << 16) | ((u32)p[i * 4 + 2] << 8)
               | (u32)p[i * 4 + 3];
    for (i = 16; i < 64; i++)
        w[i] = w[i - 16] + (ror(w[i - 15], 7) ^ ror(w[i - 15], 18) ^ (w[i - 15] >> 3))
               + w[i - 7] + (ror(w[i - 2], 17) ^ ror(w[i - 2], 19) ^ (w[i - 2] >> 10));
    a = c->h[0]; b = c->h[1]; cc = c->h[2]; d = c->h[3];
    e = c->h[4]; f = c->h[5]; g = c->h[6]; h = c->h[7];
    for (i = 0; i < 64; i++) {
        t1 = h + (ror(e, 6) ^ ror(e, 11) ^ ror(e, 25)) + ((e & f) ^ (~e & g)) + K[i] + w[i];
        t2 = (ror(a, 2) ^ ror(a, 13) ^ ror(a, 22)) + ((a & b) ^ (a & cc) ^ (b & cc));
        h = g; g = f; f = e; e = d + t1;
        d = cc; cc = b; b = a; a = t1 + t2;
    }
    c->h[0] += a; c->h[1] += b; c->h[2] += cc; c->h[3] += d;
    c->h[4] += e; c->h[5] += f; c->h[6] += g; c->h[7] += h;
}

void Sha256_Init(Sha256 *c)
{
    memset(c, 0, sizeof(*c));
    c->h[0] = 0x6A09E667u; c->h[1] = 0xBB67AE85u; c->h[2] = 0x3C6EF372u; c->h[3] = 0xA54FF53Au;
    c->h[4] = 0x510E527Fu; c->h[5] = 0x9B05688Cu; c->h[6] = 0x1F83D9ABu; c->h[7] = 0x5BE0CD19u;
}

void Sha256_Update(Sha256 *c, const void *data, u32 len)
{
    const u8 *p = (const u8 *)data;
    u32 take;

    c->bits += (u64)len * 8u;
    while (len) {
        take = 64u - c->fill;
        if (take > len) take = len;
        memcpy(c->block + c->fill, p, take);
        c->fill += take;
        p += take;
        len -= take;
        if (c->fill == 64) {
            compress(c, c->block);
            c->fill = 0;
        }
    }
}

void Sha256_FinalHex(Sha256 *c, char *hexOut)
{
    static const char HEXL[] = "0123456789abcdef";
    u64 bits = c->bits;
    u32 i;

    c->block[c->fill++] = 0x80;                    // Update() always leaves fill < 64
    if (c->fill > 56) {
        while (c->fill < 64) c->block[c->fill++] = 0;
        compress(c, c->block);
        c->fill = 0;
    }
    while (c->fill < 56) c->block[c->fill++] = 0;
    for (i = 0; i < 8; i++) c->block[56 + i] = (u8)(bits >> (56 - i * 8));
    compress(c, c->block);
    c->fill = 0;
    for (i = 0; i < 32; i++) {
        hexOut[i * 2]     = HEXL[(c->h[i / 4] >> (28 - (i % 4) * 8)) & 0xF];
        hexOut[i * 2 + 1] = HEXL[(c->h[i / 4] >> (24 - (i % 4) * 8)) & 0xF];
    }
    hexOut[64] = 0;
}
