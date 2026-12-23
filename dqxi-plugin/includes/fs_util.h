#pragma once
#include <3ds/types.h>

// Thin SD helpers over fs:USER (no newlib stdio: keeps the plugin tiny + heap-safe).
Result FsuInit(void);

// mkdir for a single absolute SD path (e.g. "/3ds/dqxi-installer/plugin"). Ignores "already exists".
Result FsuMkdir(const char *path);

// Overwrite-write a whole buffer to an absolute SD path. Creates/truncates.
Result FsuWrite(const char *path, const void *buf, u32 len);

// Read up to maxLen bytes from an absolute SD path into buf. Returns bytes read (0 if missing).
u32    FsuRead(const char *path, void *buf, u32 maxLen);

// Appends a buffer at the current end of a file (created if absent). `newSize` (may be NULL)
// receives the size after the write, read from the open file: no separate stat.
Result FsuAppend(const char *path, const void *buf, u32 len, u64 *newSize);

// Reads up to maxLen bytes starting at `offset`. Returns bytes read (0 if missing).
u32    FsuReadAt(const char *path, u64 offset, void *buf, u32 maxLen);

// Copy an SD file to another SD path. Returns 0 on success.
Result FsuCopy(const char *src, const char *dst);

// Find the lexicographically-last (newest by name) "crash_dump_*.dmp" under /luma/dumps/arm11.
// Writes its full path into outPath (size cap). Returns true if one was found.
bool   FsuLatestLumaDump(char *outPath, u32 outSize);

// Size of a file; false when absent.
bool   FsuSize(const char *path, u64 *size);

// Opens for reading; false when absent. Caller closes with FSFILE_Close.
bool   FsuOpenRead(const char *path, Handle *out);

// Creates or truncates, keeps the handle open for later FSFILE_Write calls (crash report).
bool   FsuOpenTruncate(const char *path, Handle *out);

// Rename/move within the SD card.
Result FsuRename(const char *from, const char *to);
