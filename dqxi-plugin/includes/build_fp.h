#pragma once
#include <3ds/types.h>
#include "sha256.h"

// Fingerprint of the installed translation build, in the exact shape the kit computes on PC
// (`captures.build_fingerprint`, see PARITY_CONTRACT.md §3). Without it, a console dump is filed
// as a legacy capture: its measured sizes are declared "not comparable" and it can never be
// attributed to a packaged build.
//
// Computed from `installed.json` (the manifest the installer wrote, which lists every romfs file
// with its size) and from the card's `code.ips`. The manifest is used instead of walking the SD
// card: the result is identical as long as the installation is sound, which "verify / repair"
// guarantees, and it costs one 100 KB read instead of a thousand stat calls.
typedef struct {
    bool present;                     // installed.json was read, or a build tag was found
    bool fromTag;                     // fingerprint taken from the build tag (build_tag.h)
    u32  build;                       // manifest or tag build number
    bool codeOk;                      // code.ips was read
    u32  codeSize;
    u32  codeCrc;                     // also written in status.txt, for cross-checking
    char codeSha[SHA256_HEX_SIZE];
    bool romfsOk;                     // the manifest listed romfs files
    u32  files;
    u64  bytes;
    char listSha[SHA256_HEX_SIZE];    // SHA-256 of the sorted "path<TAB>size<LF>" lines
} BuildFingerprint;

// Reads and hashes; call once from the plugin thread (it allocates). Logs what it found.
void BuildFp_Compute(void);

// Never NULL; all-zero until BuildFp_Compute has run.
const BuildFingerprint *BuildFp_Get(void);
