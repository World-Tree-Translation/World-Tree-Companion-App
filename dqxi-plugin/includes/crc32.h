#pragma once
#include <3ds/types.h>

// Standard CRC32 (zlib polynomial 0xEDB88320), the one the kit's manifests and the save files use.
// Shared by env_check (code.ips and the code zones) and build_fp (the build fingerprint).

// Running CRC: pass 0 for the first block, then the previous return value.
u32 Crc32_Buffer(u32 crc, const void *data, u32 len);

// CRC of a whole SD file, 0 when it is missing or empty.
u32 Crc32_File(const char *path);
