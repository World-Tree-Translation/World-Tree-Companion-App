#ifndef BUILD_TAG_HOST
#include <3ds.h>
#include "log_ring.h"
#endif
#include <string.h>
#include "build_tag.h"
#include "crc32.h"

static const char kMagic[8] = { 'D', 'Q', 'X', 'I', 'B', 'L', 'D', '1' };

static u32 le32(const u8 *p)
{
    return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}

static void hex_of(const u8 *src, u32 n, char *out)
{
    static const char digits[] = "0123456789abcdef";
    u32 i;

    for (i = 0; i < n; i++) {
        out[2 * i] = digits[src[i] >> 4];
        out[2 * i + 1] = digits[src[i] & 15];
    }
    out[2 * n] = 0;
}

// Appends the decimal digits of v at out[*n] (no terminator).
static void put_dec(char *out, u32 *n, u32 v)
{
    char tmp[10];
    u32 k = 0;

    do { tmp[k++] = (char)('0' + v % 10u); v /= 10u; } while (v);
    while (k) out[(*n)++] = tmp[--k];
}

// "b42", "v1" (minor 0) or "v1.2"; at most 12 characters ("v65535.65535").
static void make_label(BuildTag *t)
{
    u32 n = 0;

    if (t->version) {
        t->label[n++] = 'v';
        put_dec(t->label, &n, t->build >> 16);
        if (t->build & 0xFFFFu) {
            t->label[n++] = '.';
            put_dec(t->label, &n, t->build & 0xFFFFu);
        }
    } else {
        t->label[n++] = 'b';
        put_dec(t->label, &n, t->build);
    }
    t->label[n] = 0;
}

const char *BuildTag_VariantName(u8 variant)
{
    return variant == 1 ? "layerfs" : variant == 2 ? "cia" : "?";
}

BuildTagState BuildTag_Parse(const u8 *raw, BuildTag *out)
{
    u32 i, n;
    bool any = false;

    memset(out, 0, sizeof(*out));
    for (i = 0; i < BUILD_TAG_LEN; i++) {
        if (raw[i]) { any = true; break; }
    }
    if (!any)
        return out->state = BUILD_TAG_ABSENT;
    out->state = BUILD_TAG_INVALID;
    if (Crc32_Buffer(0, raw, 100) != le32(raw + 100)) return out->state;
    if (memcmp(raw, kMagic, 8) != 0 || raw[8] != 1) return out->state;
    if ((raw[9] != 1 && raw[9] != 2) || (raw[10] & ~3u) || raw[11] || le32(raw + 96)) return out->state;
    if ((raw[10] & 2u) && (le32(raw + 12) >> 16) == 0) return out->state;     // version 0 does not exist
    for (n = 0; n < 4 && raw[16 + n]; n++) {
        u8 c = raw[16 + n];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')))
            return out->state;
    }
    if (n == 0) return out->state;
    for (i = n; i < 4; i++) {
        if (raw[16 + i]) return out->state;     // padding after the name must be zero
    }
    memcpy(out->lang, raw + 16, n);
    out->lang[n] = 0;
    out->variant = raw[9];
    out->test = (raw[10] & 1) != 0;
    out->build = le32(raw + 12);
    out->version = (raw[10] & 2) != 0;
    make_label(out);
    out->romfsFiles = le32(raw + 20);
    out->romfsBytes = le32(raw + 24);
    out->codeSize = le32(raw + 28);
    hex_of(raw + 32, 32, out->listSha);
    hex_of(raw + 64, 32, out->codeSha);
    return out->state = BUILD_TAG_OK;
}

#ifndef BUILD_TAG_HOST
static BuildTag s_tag;

void BuildTag_Read(void)
{
    MemInfo info;
    PageInfo page;
    u8 raw[BUILD_TAG_LEN];

    memset(&s_tag, 0, sizeof(s_tag));
    // The slot is inside one page (0x79A000..0x79B000); check that page is mapped readable before
    // touching it, so a different game version can never fault the plugin here.
    if (R_FAILED(svcQueryMemory(&info, &page, BUILD_TAG_VA)) || !(info.perm & MEMPERM_READ)
        || BUILD_TAG_VA + BUILD_TAG_LEN > info.base_addr + info.size) {
        LogPush(LK_INFO, "build tag: slot not readable");
        return;
    }
    memcpy(raw, (const void *)BUILD_TAG_VA, BUILD_TAG_LEN);
    BuildTag_Parse(raw, &s_tag);
    if (s_tag.state == BUILD_TAG_OK)
        LogPushf(LK_INFO, "build tag: %s %s %s%s", s_tag.lang, s_tag.label,
                 BuildTag_VariantName(s_tag.variant), s_tag.test ? " test" : "");
    else
        LogPush(LK_INFO, s_tag.state == BUILD_TAG_ABSENT ? "build tag: none (development build)"
                                                         : "build tag: INVALID");
}

const BuildTag *BuildTag_Get(void)
{
    return &s_tag;
}
#endif
