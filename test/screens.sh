#!/usr/bin/env bash
# screens.sh OUTDIR -- every way through the session, side by side, each with
# every frame's length counted: left (the opponent goes; FIRE finds another, a
# wait, RESET plays alone), alone (RESET while waiting), noname (a FujiNet with
# no username), late (the opponent comes 12 s after), nonet (no relay there).
# About 40 s. Prints what happened; the frames that are not 262 lines are ODD.
set -u
cd "$(dirname "$0")/.."
O=$(realpath -m "$1"); mkdir -p "$O"
M=test/match.sh
( ENV2=QUITAT=200 END=5000 SNAP=${SNAPL:-500,501,800,801} KEYS=700:fire,1000:reset $M "$O/left" 1500
) > /dev/null 2>&1 &
( ONLY=1 END=5000 KEYS=300:reset SNAP=250,251 $M "$O/alone" 900 ) > /dev/null 2>&1 &
( NAME1=- END=300 $M "$O/noname" 900 ) > /dev/null 2>&1 &
( LATE=12 END=300 $M "$O/late" 1500 ) > /dev/null 2>&1 &
( ONLY=1 NORELAY=1 END=5000 SNAP=100,101,150,151 $M "$O/nonet" 900 ) > /dev/null 2>&1 &
wait
for t in left/c1 alone/c1 noname/c1 noname/c2 late/c1 nonet/c1; do
    echo "== $t"; grep -E '^(ODD|bank|LOCAL|EVERY|SUMM|TIME)' "$O/$t/probe.log"
done
grep -h 'match:' "$O"/*/relay.log
