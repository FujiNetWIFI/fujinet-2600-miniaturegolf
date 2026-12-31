#!/usr/bin/env bash
# local.sh OUTDIR -- LOCAL PLAY is the stock game: bank 3, cut out of the image
# and run as a cartridge of its own on the nine-hole recording, leaves the same
# RAM as the dump on every frame. ($FE-$FF, the stack, hold return addresses,
# $1xxx where stock's are $Fxxx: the same place to a 6507.)
set -euo pipefail
cd "$(dirname "$0")/.."
O=${1:-build/local}; mkdir -p "$O"
dd if=build/minigolf.bin of="$O/bank3.a26" bs=2048 skip=3 count=1 status=none
SDL_VIDEODRIVER=dummy MODE=stock FRAMEPC=10BB ININ=test/rec/nine.in RAMOUT="$O/ram" build/mgprobe "$O" "$O/bank3.a26" 60000 > "$O/out.txt" 2>&1
python3 - "$O/ram" build/solo/ref.ram <<'PY'
import sys
a, b = (open(n, "rb").read() for n in sys.argv[1:])
bad = sum(a[k:k + 0x7A] != b[k:k + 0x7A] for k in range(0, len(b), 128))
print("local play: %d frames, %d differ from stock" % (len(b) // 128, bad))
sys.exit(bad != 0 or len(a) != len(b))
PY
