#!/usr/bin/env bash
# faults.sh OUTDIR -- what goes wrong, side by side, in about a minute: a cell
# changed under the watcher and under the putter, in mid-turn and just before
# the turn changes hands; either player gone on either turn; a console switched
# off without a word; a rematch from each side; the two difficulty switches
# set apart; the Python relay.
set -u
cd "$(dirname "$0")/.."
O=$(realpath -m "$1"); mkdir -p "$O"
m() { local t=$1 f=$2; shift 2; env "$@" test/match.sh "$O/$t" "$f" > /dev/null 2>&1 & }
m fixwatch 2200 ENV2=CORRUPT=600:97:20 END=1500
m fixputt  2200 ENV1=CORRUPT=600:97:20 END=1500
m fixswap  1500 START=2900 ENV1=CORRUPT=2999:97:20 END=3600
m gone1    2200 START=2900 ENV1=QUITAT=3700 END=5000
m gone2    2200 START=2900 ENV2=QUITAT=3700 END=5000
m off      2600 START=2900 CUT=11 END=9000
m again1   3000 START=44400 ENV1=REMATCH=1 END=99999
m again2   3000 START=44400 ENV2=REMATCH=1 END=99999
m switch   1500 START=2900 ENV2=DIFFSW=1 END=3600
m python   1500 START=2900 END=3600 RELAY=py
wait
rc=0
ck() { local t=$1 what=$2; shift 2; if "$@" > /dev/null 2>&1; then echo "PASS $t: $what"; else echo "FAIL $t: $what"; rc=1; fi; }
log() { cat "$O/$1"/c$2/probe.log; }
agree() { python3 tools/cmpruns.py "$O/$1/c1.ram" "$O/$1/c2.ram"; }
mended() { agree "$1" | python3 -c 'import re,sys; n=re.findall(r"\d+", sys.stdin.read()); sys.exit(not (len(n) == 4 and int(n[3]) - int(n[2]) < 130 and int(n[0]) > 700))'; }
for t in fixwatch fixputt fixswap; do ck $t "asked once, mended, and in step to the end" mended $t; done
said() { log "$1" "$2" | grep -q "$3"; }
ck gone1 "player 2 is told, on their own turn" said gone1 2 'bank 0.*SERR 2'
ck gone2 "player 1 is told, watching" said gone2 1 'bank 0.*SERR 2'
ck off "player 2 is told, though player 1 said nothing" said off 2 'bank 0.*SERR 2'
ck off "player 1's console gives up by itself" said off 1 'bank 0.*SERR 1'
for i in 1 2; do ck again$i "a rematch" said again$i $i REMATCH; ck again$i "in step through it" agree again$i; done
ck switch "in step" agree switch
ck python "in step over the Python relay" agree python
long=$(cat "$O"/*/c?/probe.log | grep '^LINES match' | grep -vc ' 262:')
ck all "every frame of every match 262 lines" test "$long" = 0
exit $rc
