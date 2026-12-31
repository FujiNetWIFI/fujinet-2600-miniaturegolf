#!/usr/bin/env bash
# solo.sh -- the replay proof, before any network. A nine-hole two-player game
# recorded on the STOCK ROM (test/rec/nine.in, one input byte a frame) is played
# through both consoles' ROMs, with frames held at random, and every state cell
# is compared with stock's on every frame. About a minute; the parts run side by
# side.   test/solo.sh [OUTDIR]
set -u
cd "$(dirname "$0")/.."
O=${1:-build/solo}; mkdir -p "$O"
export SDL_VIDEODRIVER=dummy
[ -s "$O/ref.ram" ] && [ "$O/ref.ram" -nt build/mgprobe ] || {
    mkdir -p "$O/ref"
    MODE=stock ININ=test/rec/nine.in RAMOUT="$O/ref.ram" build/mgprobe "$O/ref" rom/minigolf.a26 60000 > "$O/ref/out.txt" 2>&1; }
one() { # tag role stall diff
    mkdir -p "$O/$1"
    MODE=solo ROLE=$2 STALLP=$3 ININ=test/rec/nine.in REFRAM="$O/ref.ram" PROBES=10E9,12BF PBANK=1 \
        nice timeout 170 build/mgprobe "$O/$1" build/mg_solo$2.bin 120000 > "$O/$1/out.txt" 2>&1
}
for r in 0 1; do for st in 0 700 980; do one r$r-$st $r $st & done; done; wait
rc=0
for r in 0 1; do for st in 0 700 980; do
    grep -h '^PASS' "$O/r$r-$st/out.txt" | sed "s/^/r$r-$st /" || { rc=1; echo "r$r-$st FAIL"; tail -6 "$O/r$r-$st/out.txt"; }
    grep -hE '^(LINES|FRAMES|PROBE|ODD)' "$O/r$r-$st/out.txt" | head -6 | sed 's/^/    /'
done; done
exit $rc
