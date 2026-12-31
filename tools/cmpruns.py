#!/usr/bin/env python3
"""cmpruns.py A.ram B.ram -- two consoles' states (frame number, then 128
bytes, as the probe's play mode writes them), compared frame for frame."""
import os
import struct
import sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mgstate  # noqa: E402


def load(name):
    d = open(name, "rb").read()
    return {struct.unpack_from("<i", d, k)[0]: d[k + 4:k + 132] for k in range(0, len(d) - 131, 132)}


a, b = load(sys.argv[1]), load(sys.argv[2])
both = sorted(set(a) & set(b))
bad = [f for f in both if any(a[f][c - 128] != b[f][c - 128] for c in mgstate.CELLS)]
print("%d frames on both consoles, %d differ%s" % (len(both), len(bad), " (%d..%d)" % (bad[0], bad[-1]) if bad else ""))
sys.exit(1 if bad and "--ok" not in sys.argv else 0)
