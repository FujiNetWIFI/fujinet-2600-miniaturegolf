# The cartridge goes here

One file, which is not in this repository:

| File | What | md5 |
|---|---|---|
| `minigolf.a26` | the 2048-byte Miniature Golf cartridge dump (Atari) | `df62a658496ac98a3aa4a6ee5719c251` |

Miniature Golf is Atari's. This repository is a patch and a relay; it is not a
place to redistribute the cartridge, so bring your own.

The disassembly is generated from the dump and never committed:

```
./build.sh disasm        # DiStella -paf -ctools/minigolf.cfg
./build.sh verify-org    # the split proved by descent, and a byte-for-byte rebuild
```
