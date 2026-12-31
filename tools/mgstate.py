"""mgstate.py -- which RAM is the game's state, in one place.

The state is every cell the next frame's logic can read that the frame did not
write first, taken at the end of the overscan. Left out, and why:
  $81-$84, $86   the attract colours' clock and mask, SELECT's debounce
  $89-$8E, $90   the score's digits and the kernel's line, rebuilt each frame
  $8F            always 2 (two players) in a match
  $9B            the unused missile's position, never written
  $9F            the sticks, rewritten before they are read
  $A2, $AF, $B0, $B3-$B7   temporaries
"""
CELLS = [0x80, 0x87, 0x88, 0x91, 0x92, 0x93, 0x94, 0x96, 0x97, 0x98, 0x99,
         0x9A, 0x9C, 0x9D, 0x9E, 0xA0, 0xA1, 0xA3, 0xA4, 0xA5, 0xA6, 0xA7,
         0xA8, 0xA9, 0xAA, 0xAB, 0xAC, 0xAD, 0xAE, 0xB1, 0xB2, 0xB8, 0xB9,
         0xBA, 0xBB, 0xBC, 0xBD, 0xBE, 0xBF, 0xC0, 0xC1]

# The last button read, as INPT4 gave it: only bit 7 is the button. The
# netplay ROM stores exactly $00 or $80.
FIRE_CELLS = (0xA0, 0xA1)


def crc(ram):
    """The checksum bank 2 computes: CLC, then ROL A / EOR cell per cell.
    `ram` is indexable by address."""
    a, c = 0, 0
    for cell in CELLS:
        a, c = ((a << 1) | c) & 0xFF, a >> 7
        a ^= ram[cell]
    return a
