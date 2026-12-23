#!/bin/sh
# run_memwalk.sh inside the dqxi-app-hosttest image (gcc), sources mounted read-only.
#   sh dqxi-plugin/tests/host/run_memwalk_docker.sh
ROOT=$(cd "$(dirname "$0")/../../.." && pwd)
case "$ROOT" in /[a-z]/*) ROOT=$(cygpath -m "$ROOT" 2>/dev/null || echo "$ROOT");; esac
MSYS_NO_PATHCONV=1 docker run --rm --network none -v "$ROOT":/src:ro dqxi-app-hosttest \
    sh /src/dqxi-plugin/tests/host/run_memwalk.sh
