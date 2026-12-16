#include <3ds.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include "save_grab.h"
#include "fs_util.h"
#include "crc32.h"
#include "log_ring.h"

#define SAVE_SLOTS          3
#define SAVE_DATA_SIZE      0xC8B0u            // DataN, 51 376 bytes
#define SAVE_FILE_MAX       SAVE_DATA_SIZE     // the largest of Data, mini and system
#define SAVE_STAMP_OFFSET   0xC780u            // u64 decimal YYYYMMDDhhmmss + 4 digits
#define SAVE_STAMP_MIN      100000000000000000ull   // 18 digits: anything shorter is not a date
#define SAVE_VERSION        0x5Eu              // footer [-8:-4]; [-4:] = CRC32 of [0 : size-8]

// Reads a whole file of the save archive into buf; returns its size, 0 when absent or too big.
static u32 ReadSaveFile(FS_Archive archive, const char *name, u8 *buf, u32 maxLen)
{
    Handle file;
    u64 size = 0;
    u32 got = 0;

    if (R_FAILED(FSUSER_OpenFile(&file, archive, fsMakePath(PATH_ASCII, name), FS_OPEN_READ, 0)))
        return 0;
    if (R_FAILED(FSFILE_GetSize(file, &size)) || size == 0 || size > maxLen
        || R_FAILED(FSFILE_Read(file, &got, 0, buf, (u32)size)) || got != (u32)size)
        got = 0;
    FSFILE_Close(file);
    return got;
}

// The stamp of DataN, 0 when the slot is empty or holds no valid date.
static u64 ReadStamp(FS_Archive archive, int slot)
{
    char name[20];
    Handle file;
    u64 stamp = 0;
    u32 got = 0;

    snprintf(name, sizeof(name), "/Data%d", slot);
    if (R_FAILED(FSUSER_OpenFile(&file, archive, fsMakePath(PATH_ASCII, name), FS_OPEN_READ, 0)))
        return 0;
    if (R_FAILED(FSFILE_Read(file, &got, SAVE_STAMP_OFFSET, &stamp, sizeof(stamp))) || got != sizeof(stamp))
        stamp = 0;
    FSFILE_Close(file);
    return (stamp >= SAVE_STAMP_MIN) ? stamp : 0;
}

// "2026-07-18 21:31:47" from 202607182131470712.
static void FormatStamp(u64 stamp, char *out, u32 outSize)
{
    char digits[24];

    snprintf(digits, sizeof(digits), "%llu", stamp);
    snprintf(out, outSize, "%.4s-%.2s-%.2s %.2s:%.2s:%.2s",
             digits, digits + 4, digits + 6, digits + 8, digits + 10, digits + 12);
}

// Footer check: version word, then the zlib CRC32 of everything before it.
static bool FooterOk(const u8 *buf, u32 size)
{
    u32 version = 0;
    u32 crc = 0;

    if (size < 8) return false;
    memcpy(&version, buf + size - 8, 4);
    memcpy(&crc, buf + size - 4, 4);
    return version == SAVE_VERSION && Crc32_Buffer(0, buf, size - 8) == crc;
}

// Copies one save file to <saveDir>/<outName>; appends "<outName>=ok|bad-crc|missing" to `report`.
static bool CopyOne(FS_Archive archive, const char *name, const char *saveDir, const char *outName,
                    u8 *buf, char *report, u32 reportSize)
{
    char path[96];
    u32 used = strlen(report);
    u32 size = ReadSaveFile(archive, name, buf, SAVE_FILE_MAX);

    if (size == 0) {
        snprintf(report + used, reportSize - used, "%s=missing\n", outName);
        return false;
    }
    snprintf(path, sizeof(path), "%s/%s", saveDir, outName);
    if (R_FAILED(FsuWrite(path, buf, size))) {
        snprintf(report + used, reportSize - used, "%s=sd-write-failed\n", outName);
        return false;
    }
    // A bad footer is still copied: the file as the game left it is the evidence.
    snprintf(report + used, reportSize - used, "%s=%s\n", outName, FooterOk(buf, size) ? "ok" : "bad-crc");
    return true;
}

bool SaveGrab_Latest(const char *dir, char *summary, u32 summarySize)
{
    FS_Archive archive;
    Result res;
    u64 stamps[SAVE_SLOTS] = {0};
    int best = -1;
    char when[24];
    char name[20];
    char saveDir[80];
    char path[96];
    char report[256];
    u8 *buf = 0;
    bool ok = false;

    res = FSUSER_OpenArchive(&archive, ARCHIVE_SAVEDATA, fsMakePath(PATH_EMPTY, ""));
    if (R_FAILED(res)) {
        snprintf(summary, summarySize, "Save: archive error %08lX", (u32)res);
        LogPushf(LK_INFO, "save grab: open archive failed %08lX", (u32)res);
        return false;
    }
    for (int slot = 0; slot < SAVE_SLOTS; slot++) {
        stamps[slot] = ReadStamp(archive, slot);
        if (stamps[slot] && (best < 0 || stamps[slot] > stamps[best]))
            best = slot;
    }
    if (best < 0) {
        snprintf(summary, summarySize, "Save: no saved slot found");
        LogPush(LK_INFO, "save grab: no dated slot");
        FSUSER_CloseArchive(archive);
        return false;
    }
    buf = (u8 *)malloc(SAVE_FILE_MAX);
    if (!buf) {
        snprintf(summary, summarySize, "Save: out of memory");
        LogPush(LK_INFO, "save grab: out of memory");
        FSUSER_CloseArchive(archive);
        return false;
    }

    FormatStamp(stamps[best], when, sizeof(when));
    snprintf(saveDir, sizeof(saveDir), "%s/save", dir);
    FsuMkdir(saveDir);
    snprintf(report, sizeof(report), "slot=%d\nsaved=%s\nstamps=%llu,%llu,%llu\n",
             best + 1, when, stamps[0], stamps[1], stamps[2]);
    snprintf(name, sizeof(name), "/Data%d", best);
    ok = CopyOne(archive, name, saveDir, "Data", buf, report, sizeof(report));
    snprintf(name, sizeof(name), "/mini_%d", best);
    CopyOne(archive, name, saveDir, "mini", buf, report, sizeof(report));
    CopyOne(archive, "/system", saveDir, "system", buf, report, sizeof(report));
    free(buf);
    FSUSER_CloseArchive(archive);

    snprintf(path, sizeof(path), "%s/slot.txt", saveDir);
    FsuWrite(path, report, strlen(report));
    if (ok)
        snprintf(summary, summarySize, "Save: slot %d, %.16s", best + 1, when);
    else
        snprintf(summary, summarySize, "Save: slot %d could not be copied", best + 1);
    LogPushf(LK_INFO, "save grab: slot %d (%s) %s", best + 1, when, ok ? "copied" : "FAILED");
    return ok;
}
