#include <3ds.h>
#include <string.h>
#include <stdio.h>
#include "fs_util.h"

static FS_Archive s_sdmc;
static bool       s_ready;

Result FsuInit(void)
{
    Result r = fsInit();
    if (R_FAILED(r)) return r;
    r = FSUSER_OpenArchive(&s_sdmc, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, ""));
    s_ready = R_SUCCEEDED(r);
    return r;
}


Result FsuMkdir(const char *path)
{
    if (!s_ready) return -1;
    Result r = FSUSER_CreateDirectory(s_sdmc, fsMakePath(PATH_ASCII, path), 0);
    // 0xC82044BE = already exists -> treat as success
    if (r == (Result)0xC82044BE) return 0;
    return r;
}

Result FsuWrite(const char *path, const void *buf, u32 len)
{
    if (!s_ready) return -1;
    Handle f;
    FS_Path p = fsMakePath(PATH_ASCII, path);
    FSUSER_DeleteFile(s_sdmc, p);   // ensure truncate
    Result r = FSUSER_OpenFile(&f, s_sdmc, p, FS_OPEN_WRITE | FS_OPEN_CREATE, 0);
    if (R_FAILED(r)) return r;
    u32 written = 0;
    r = FSFILE_Write(f, &written, 0, buf, len, FS_WRITE_FLUSH | FS_WRITE_UPDATE_TIME);
    FSFILE_Close(f);
    return r;
}

u32 FsuRead(const char *path, void *buf, u32 maxLen)
{
    if (!s_ready) return 0;
    Handle f;
    if (R_FAILED(FSUSER_OpenFile(&f, s_sdmc, fsMakePath(PATH_ASCII, path), FS_OPEN_READ, 0)))
        return 0;
    u32 got = 0;
    FSFILE_Read(f, &got, 0, buf, maxLen);
    FSFILE_Close(f);
    return got;
}

Result FsuAppend(const char *path, const void *buf, u32 len, u64 *newSize)
{
    Handle f;
    u64 size = 0;
    u32 written = 0;
    Result r;
    if (!s_ready) return -1;
    r = FSUSER_OpenFile(&f, s_sdmc, fsMakePath(PATH_ASCII, path), FS_OPEN_WRITE | FS_OPEN_CREATE, 0);
    if (R_FAILED(r)) return r;
    // The end is asked of the open file, not remembered: someone else may have emptied it.
    r = FSFILE_GetSize(f, &size);
    if (R_SUCCEEDED(r))
        r = FSFILE_Write(f, &written, size, buf, len, FS_WRITE_FLUSH | FS_WRITE_UPDATE_TIME);
    FSFILE_Close(f);
    if (newSize) *newSize = size + written;
    return r;
}

u32 FsuReadAt(const char *path, u64 offset, void *buf, u32 maxLen)
{
    Handle f;
    u32 got = 0;
    if (!s_ready) return 0;
    if (R_FAILED(FSUSER_OpenFile(&f, s_sdmc, fsMakePath(PATH_ASCII, path), FS_OPEN_READ, 0)))
        return 0;
    FSFILE_Read(f, &got, offset, buf, maxLen);
    FSFILE_Close(f);
    return got;
}

Result FsuCopy(const char *src, const char *dst)
{
    if (!s_ready) return -1;
    Handle in;
    Result r = FSUSER_OpenFile(&in, s_sdmc, fsMakePath(PATH_ASCII, src), FS_OPEN_READ, 0);
    if (R_FAILED(r)) return r;
    u64 size = 0;
    FSFILE_GetSize(in, &size);

    Handle out;
    FS_Path dp = fsMakePath(PATH_ASCII, dst);
    FSUSER_DeleteFile(s_sdmc, dp);
    r = FSUSER_OpenFile(&out, s_sdmc, dp, FS_OPEN_WRITE | FS_OPEN_CREATE, 0);
    if (R_FAILED(r)) { FSFILE_Close(in); return r; }

    static u8 chunk[0x4000];
    u64 off = 0;
    while (off < size) {
        u32 toRead = (size - off > sizeof(chunk)) ? sizeof(chunk) : (u32)(size - off);
        u32 got = 0, put = 0;
        if (R_FAILED(FSFILE_Read(in, &got, off, chunk, toRead)) || got == 0) break;
        FSFILE_Write(out, &put, off, chunk, got, FS_WRITE_FLUSH);
        off += got;
    }
    FSFILE_Close(in);
    FSFILE_Close(out);
    return 0;
}

bool FsuLatestLumaDump(char *outPath, u32 outSize)
{
    if (!s_ready) return false;
    Handle dir;
    if (R_FAILED(FSUSER_OpenDirectory(&dir, s_sdmc,
            fsMakePath(PATH_ASCII, "/luma/dumps/arm11"))))
        return false;

    char best[64] = {0};
    FS_DirectoryEntry entry;
    u32 read = 1;
    while (read) {
        if (R_FAILED(FSDIR_Read(dir, &read, 1, &entry)) || read == 0) break;
        // entry.name is UTF-16; downcast ascii
        char name[64];
        u32 i = 0;
        for (; i < sizeof(name) - 1 && entry.name[i]; ++i) name[i] = (char)entry.name[i];
        name[i] = 0;
        if (strncmp(name, "crash_dump_", 11) == 0) {
            if (strcmp(name, best) > 0) { strncpy(best, name, sizeof(best) - 1); best[sizeof(best)-1]=0; }
        }
    }
    FSDIR_Close(dir);
    if (!best[0]) return false;
    snprintf(outPath, outSize, "/luma/dumps/arm11/%s", best);
    return true;
}

bool FsuSize(const char *path, u64 *size)
{
    Handle f;
    *size = 0;
    if (!s_ready) return false;
    if (R_FAILED(FSUSER_OpenFile(&f, s_sdmc, fsMakePath(PATH_ASCII, path), FS_OPEN_READ, 0)))
        return false;
    FSFILE_GetSize(f, size);
    FSFILE_Close(f);
    return true;
}

bool FsuOpenRead(const char *path, Handle *out)
{
    *out = 0;
    if (!s_ready) return false;
    return R_SUCCEEDED(FSUSER_OpenFile(out, s_sdmc, fsMakePath(PATH_ASCII, path), FS_OPEN_READ, 0));
}

bool FsuOpenTruncate(const char *path, Handle *out)
{
    Result r;
    *out = 0;
    if (!s_ready) return false;
    r = FSUSER_OpenFile(out, s_sdmc, fsMakePath(PATH_ASCII, path), FS_OPEN_WRITE | FS_OPEN_CREATE, 0);
    if (R_FAILED(r)) { *out = 0; return false; }
    FSFILE_SetSize(*out, 0);
    return true;
}

Result FsuRename(const char *from, const char *to)
{
    if (!s_ready) return -1;
    FSUSER_DeleteFile(s_sdmc, fsMakePath(PATH_ASCII, to));
    return FSUSER_RenameFile(s_sdmc, fsMakePath(PATH_ASCII, from), s_sdmc, fsMakePath(PATH_ASCII, to));
}
