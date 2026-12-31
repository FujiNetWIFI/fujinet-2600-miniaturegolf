#!/usr/bin/env bash
# game.sh OUTDIR [PARTS] -- a whole nine-hole game over the relay in about a
# minute: tools/parts.py cuts the recording into parts and each is a match of
# its own, two consoles in real time, side by side. match.sh's environment
# applies to all. Pass, for each part: nobody differs from stock or from the
# other console, nobody asked for a repair, the putter never waited, and every
# frame of the match was 262 lines.
set -uo pipefail
cd "$(dirname "$0")/.."
OUT=$(realpath -m "$1"); WANT=${2:-}; mkdir -p "$OUT"
python3 tools/parts.py build/solo/ref.ram test/rec/nine.in ${PART:-3100} > "$OUT/parts"
while read -r k a b hole who; do
    [ -z "$WANT" ] || [[ " $WANT " == *" $k "* ]] || continue
    START=$a END=$b test/match.sh "$OUT/p$k" $((b - a + 900)) > /dev/null 2>&1 &
    sleep 0.2
done < "$OUT/parts"
wait
rc=0 np=0 tot=0 pauses=0 most=0 turns=0
while read -r k a b hole who; do
    [ -z "$WANT" ] || [[ " $WANT " == *" $k "* ]] || continue
    o=$OUT/p$k; ok=1
    c=$(python3 tools/cmpruns.py "$o/c1.ram" "$o/c2.ram") || ok=0
    odd=$(cat "$o"/c?/probe.log | grep '^LINES match' | grep -vc ' 262:'); [ "$odd" = 0 ] || ok=0
    for i in 1 2; do
        s=$(grep -h '^SUMMARY' "$o/c$i/probe.log")
        [[ "$s" == *" 0 differ from stock" && "$s" == *" stalls 0 (most 0) | watching"* && "$s" == *"reqs 0 snaps 0"* ]] || ok=0
        p=$(sed -E 's/.* in ([0-9]+) pauses \(most ([0-9]+)\).*/\1 \2/' <<< "$s")
        pauses=$((pauses + ${p% *})); [ "${p#* }" -le $most ] || most=${p#* }
    done
    np=$((np + 1)); tot=$((tot + ${c%% *}))
    if [ $ok = 0 ]; then rc=1; echo "part $k (hole $hole, frames $a-$b) FAIL: $c; odd frame lengths $odd"; grep -h '^SUMMARY' "$o"/c?/probe.log | sed 's/^/    /'; fi
done < "$OUT/parts"
echo "$([ $rc = 0 ] && echo PASS || echo FAIL): $np parts, $tot frames on both consoles; watcher's pauses $pauses, longest $most frames"
exit $rc
