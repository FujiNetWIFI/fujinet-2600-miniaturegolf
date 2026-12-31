"""patches.py -- every change networked Miniature Golf makes to the stock game.

The original source is never edited. rom/minigolf.asm is GENERATED from the
dump (./build.sh disasm) and these patches are applied to it on every build by
tools/mkgame.py; tools/check_patch.py then fails the build on any byte of bank
1 that differs from the stock bank without being declared here, and on any
declaration that changed nothing.

Each patch is anchored on a LINE NUMBER of rom/minigolf.asm and the exact
instruction text that line holds (whitespace-insensitive), so a regenerated
disassembly that moved a line is a loud build error, not a silent mis-patch.

EVERY PATCH KEEPS ITS SIZE: no address in the bank moves, and the kernel is
untouched. The two reads of SWCHB that choose colours (F03C, F185) stay the
console's own: colour or black and white is each player's business.
"""

INPUTS = [
    dict(name="RESET and SELECT are WSWB's, not the console's",
         line=110, addr=0xF073, old="LDA    SWCHB", new=".byte $AD,WSWB,$00"),
    dict(name="the hole's speed limit goes by the putter's difficulty",
         line=454, addr=0xF32A, old="AND    SWCHB", new=".byte $2D,WSWB,$00"),
    dict(name="the button is WFIR's (both players' alike)",
         line=612, addr=0xF43F, old="LDA    INPT4,X", new="LDA    WFIR,X"),
    dict(name="the ball's roll goes by the putter's difficulty",
         line=666, addr=0xF4A4, old="AND    SWCHB", new=".byte $2D,WSWB,$00"),
    dict(name="the button again, kept for the next press",
         line=685, addr=0xF4C8, old="LDA    INPT4,X", new="LDA    WFIR,X"),
]

HOOKS = [
    # The tail's VBS stores WSTK in $9F, as this did with SWCHA, and comes back
    # to $F0C0 -- or, on a stall frame, to $F0D3, past all of the logic.
    dict(name="the sticks, or a stall: the tail's VBS",
         line=146, addr=0xF0BB, old="LDA    SWCHA", label="LF0BB", new="JMP    VBS"),
    dict(name="the vblank's spin: into bank 2",
         line=167, addr=0xF0E9, old="LDA    INTIM", label="LF0E9", new="JMP    TONETVB"),
    dict(name="(the spin's branch: dead, two filler bytes)",
         line=168, addr=0xF0EC, old="BNE    LF0E9", new=".byte $EA,$EA"),
    # A stall frame walks no club and steps no sound: OVS skips to the spin.
    dict(name="the club, or a stall: the tail's OVS",
         line=332, addr=0xF229, old="JSR    LF4CD", new="JMP    OVS"),
    dict(name="the overscan's spin: into bank 2",
         line=407, addr=0xF2BF, old="LDA    INTIM", label="LF2BF", new="JMP    TONETOS"),
    dict(name="(the spin's branch: dead, two filler bytes)",
         line=408, addr=0xF2C2, old="BNE    LF2BF", new=".byte $EA,$EA"),
]

GROUPS = {"INPUTS": INPUTS, "HOOKS": HOOKS}
