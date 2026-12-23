#!/bin/sh
# Host tests of the plugin's heap walks and memory history (memwalk_driver.c), then mutation:
# every line of sources/heapwalk.c marked "GUARD:<name>" is removed in turn, and the tests must
# FAIL (or hang, stopped by a timeout) for each. A guard whose removal goes unnoticed is untested.
#   sh dqxi-plugin/tests/host/run_memwalk.sh          (needs gcc; or run_memwalk_docker.sh)
# Exit code 0 = all checks pass and every mutant is caught.
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
PLUGIN=$(cd "$HERE/../.." && pwd)
CC=${HOST_CC:-gcc}
WORK=${MEMWALK_WORK:-$(mktemp -d "${TMPDIR:-/tmp}/memwalk.XXXXXX")}
mkdir -p "$WORK"
CFLAGS="-std=gnu11 -O1 -Wall -Wextra -Werror -DDQXI_PLUGIN_HOST -I $HERE/shim -I $PLUGIN/includes"

build() {   # build <heapwalk.c> <exe> [extra flags]
    $CC $CFLAGS ${3:-} "$1" "$PLUGIN/sources/memhist.c" "$PLUGIN/sources/fmt.c" "$HERE/memwalk_driver.c" -o "$2"
}

status=0
build "$PLUGIN/sources/heapwalk.c" "$WORK/memwalk" || { echo "BUILD FAILED"; exit 1; }
if timeout 60 "$WORK/memwalk"; then echo "tests: PASS"; else echo "tests: FAIL"; status=1; fi

guards=$(grep -o 'GUARD:[a-z]*' "$PLUGIN/sources/heapwalk.c" | cut -d: -f2)
[ -n "$guards" ] || { echo "no GUARD line found in heapwalk.c"; exit 1; }
for g in $guards; do
    sed "/GUARD:$g\$/s/^.*\$/        ;/" "$PLUGIN/sources/heapwalk.c" > "$WORK/heapwalk_$g.c"
    if cmp -s "$PLUGIN/sources/heapwalk.c" "$WORK/heapwalk_$g.c"; then
        echo "mutant $g: guard line not removed"; status=1; continue
    fi
    # a removed cap leaves its parameter unused: that warning is expected in a mutant
    build "$WORK/heapwalk_$g.c" "$WORK/memwalk_$g" -Wno-unused-parameter || { echo "mutant $g: BUILD FAILED"; status=1; continue; }
    if timeout 20 "$WORK/memwalk_$g" > "$WORK/memwalk_$g.out" 2>&1; then
        echo "mutant $g: NOT CAUGHT (tests still pass without this guard)"; status=1
    else
        echo "mutant $g: caught ($(grep -c '^FAIL' "$WORK/memwalk_$g.out") failing check(s)$(tail -1 "$WORK/memwalk_$g.out" | grep -q 'checks' || echo ', hang or crash'))"
    fi
done
[ -z "${MEMWALK_WORK:-}" ] && rm -rf "$WORK"
[ $status -eq 0 ] && echo "memwalk: ALL GOOD" || echo "memwalk: FAILED"
exit $status
