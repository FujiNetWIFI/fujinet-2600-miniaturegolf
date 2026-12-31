#!/usr/bin/env python3
"""parts.py REF.ram GAME.in [FRAMES] -- cut a recorded game (its state file, 128 bytes
a frame) into parts of at most FRAMES, for test/game.sh to play side by side.
A line a part: number, first frame, last frame, hole, who has the turn. A part
starts with the ball at rest and the club clear of it, so no collision latch is
carried in from the frame before; and, on player 2's turn, with the stick idle,
because player 1's console runs that one frame before it hands the turn over.
They overlap by 120 frames."""
import sys
d = open(sys.argv[1], "rb").read()
keys = open(sys.argv[2], "rb").read()
size = int(sys.argv[3]) if len(sys.argv) > 3 else 3100
last = len(d) // 128 - 42


def calm(f):
    r = d[f * 128:f * 128 + 128]
    return not (r[0x29] | r[0x2A] | r[0] & 0x80) and abs(r[0x1C] - r[0x1D]) > 14 \
        and (not r[0x11] or keys[f] == 0x1F)


at, k = 0, 1
while at < last - 200:
    nxt = min(at + size, last)
    while nxt < last and not calm(nxt):
        nxt -= 1
    print(k, at, min(nxt + 120, last), d[at * 128 + 0x12] + 1, d[at * 128 + 0x11] + 1)
    at, k = nxt, k + 1
