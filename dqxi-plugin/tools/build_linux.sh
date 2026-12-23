#!/bin/sh
# Builds the plugin on Linux without a native devkitPro: the ELF in the devkitpro/devkitarm Docker
# image, then the .3gx with a Linux build of 3gxtool 1.3 (writes 3GX$0002; the bundled
# tools/3gxtool.exe needs msys-2.0.dll). Build 3gxtool once:
#   git clone https://gitlab.com/thepixellizeross/3gxtool.git && cd 3gxtool && git checkout 9d9494b
#   git submodule update --init --recursive && mkdir build && cd build && cmake .. && make
# then point GXTOOL at it (default ~/opt/3gxtool-src/build-linux/3gxtool).
#   sh dqxi-plugin/tools/build_linux.sh            release plugin  -> dqxi-plugin.3gx
#   sh dqxi-plugin/tools/build_linux.sh MEMWATCH=1 debug build     -> dqxi-plugin-mem.3gx
set -eu
PLUGIN=$(cd "$(dirname "$0")/.." && pwd)
GXTOOL=${GXTOOL:-$HOME/opt/3gxtool-src/build-linux/3gxtool}
NAME=dqxi-plugin
[ "${1:-}" = "MEMWATCH=1" ] && NAME=dqxi-plugin-mem
[ -x "$GXTOOL" ] || { echo "3gxtool not found: $GXTOOL (see the comment at the top of this script)"; exit 1; }
rm -f "$PLUGIN/$NAME.elf" "$PLUGIN/$NAME.3gx"
# make stops at the .3gx step (no tools/3gxtool in the image): only the ELF is wanted from it.
docker run --rm --user "$(id -u):$(id -g)" -v "$PLUGIN":/w/dqxi-plugin -w /w/dqxi-plugin \
    devkitpro/devkitarm:latest make ${1:-} 2>&1 | grep -v '3gxtool\|Error 127\|Error 2$' || true
[ -f "$PLUGIN/$NAME.elf" ] || { echo "ELF not built"; exit 1; }
"$GXTOOL" -s "$PLUGIN/$NAME.elf" "$PLUGIN/dqxi-plugin.plgInfo" "$PLUGIN/$NAME.3gx"
printf 'magic: '; head -c 8 "$PLUGIN/$NAME.3gx"; echo
printf 'version: '; strings "$PLUGIN/$NAME.3gx" | grep -m1 -E '^0\.[0-9]+\.[0-9]+(-mem)?$'
