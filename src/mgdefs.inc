; mgdefs.inc -- networked Miniature Golf's equates: banks, the netcode's RAM,
; the wire format. No TIA or RIOT names: bank 1 is DiStella's source, which
; defines its own, and two definitions of VSYNC are an error.
; tools/mkcells.py reads this file for the probes: keep one EQU a line.

; ---------------- banks ----------------
BANKBOOT EQU    0               ; boot, session, k36 screens
BANKGAME EQU    1               ; the stock game plus tools/patches.py
BANKNET EQU     2               ; the frame boundary and the transport
BANKSTOK EQU    3               ; the stock game, verbatim: LOCAL PLAY
NBANKS  EQU     7               ; 7 + the fixed half = 16K

; Where the game is entered, as bank 1 and bank 3 map it ($F000 = $1000 on a
; 6507: the stock code never reads past $F7FF, so it needs no rebase).
G_COLD  EQU     $1000           ; power-on: clears everything (bank 3)
G_START EQU     $10B8           ; set the hole up, then the vblank's logic
G_TOP   EQU     $102C           ; the top of the frame
G_LOGIC EQU     $10C0           ; the logic, the sticks just stored
G_POS   EQU     $10D3           ; past it: position the objects and draw
G_VBRET EQU     $10EE           ; after the vblank's spin
G_CLUB  EQU     $14CD           ; walk the club (a subroutine)
G_SOUND EQU     $122C           ; the overscan after it

; Bank 2's fixed entries.
N_OS    EQU     $1000           ; the overscan's spin
N_VB    EQU     $1003           ; the vblank's spin

; ---------------- the netcode's RAM ----------------
; The game uses $80-$C1 and its stack never passes $FA; bank 2 calls three
; deep. $C2-$F3 is therefore ours.
WSTK    EQU     $C2             ; the frame's stick, as SWCHA, both ports alike
WFIR    EQU     $C3             ; the frame's button as INPT4, then INPT5: the
WFIR1   EQU     $C4             ;   game reads `LDA WFIR,X`
WSWB    EQU     $C5             ; SWCHB: RESET, SELECT, the difficulties
FLG     EQU     $C6             ; F_* below
FLG2    EQU     $C7             ; G_* below
NST     EQU     $C8             ; the transport's state, bits 0-2
NSEQ    EQU     $C9             ; the transaction in flight's sequence number
WDOG    EQU     $CA             ; quarters of a stalled frame since one ran
RXAV    EQU     $CB             ; bytes known waiting (STATUS)
RH      EQU     $CC             ; the ring: its head, and how many are in it
RN      EQU     $CD
NSENT   EQU     $CE             ; what the WRITE in flight carries (NSENT_*)
RCUR    EQU     $CF             ; the run: its input...
RRUN    EQU     $D0             ; ...and its frames, counted up (putting) or
                                ;   down (watching)
PBT     EQU     $D1             ; frames buffered so far
PBN     EQU     $D2             ; ...of this many before playing on
CHKT    EQU     $D3             ; frames put, for the periodic checksum
SNPI    EQU     $D4             ; the next cell of a snapshot being taken
T0      EQU     $D5
T1      EQU     $D6
POLL    EQU     $D7             ; $81 when STATUS was last asked
SROLE   EQU     $D8             ; 0: player 1, putts first. 1: player 2
SERR    EQU     $D9             ; why the session ended (SE_*)
CTLB    EQU     $DA             ; a control byte to send, 0 = none
RING    EQU     $DB             ; 16 bytes: to send while putting, received
RINGSZ  EQU     16              ;   while watching. Never both at once.

F_STALL EQU     $80             ; the next frame is a stall (tested by BIT)
F_LIVE  EQU     $40             ; we are putting (tested by BIT)
F_RTX   EQU     $20             ; the ring holds bytes to SEND
F_SNAP  EQU     $10             ; our state is to be sent, and is standing still
F_SRX   EQU     $08             ; a snapshot is coming out of the ring
F_TURNP EQU     $02             ; the turn is ours, once the state agrees
F_REQ   EQU     $01             ; a snapshot has been asked for

G_RST   EQU     $01             ; a rematch is wanted
G_BUF   EQU     $02             ; filling the buffer before playing on
G_SEEN  EQU     $04             ; the RESET switch is still down
G_SNQ   EQU     $08             ; the other console asked for our state

NSENT_SNAP EQU  $80             ; else 1-8: that many ring bytes
NSENT_CTL EQU   $40

; ---------------- the wire ----------------
; ONE BYTE IS A RUN OF FRAMES: bits 7-5 how many less one, bit 4 the button
; (1 = up), bits 3-0 the stick, right left down up, 0 = pushed. Opposite
; directions are never sent together, so a stick of 0000 cannot happen, and a
; byte whose low nibble is 0 is a CONTROL: its kind in bits 7-5, bit 4 for it.
IN_IDLE EQU     $1F
WC_CHECK EQU    $00             ; + checksum: the state before the next frame
WC_TURN EQU     $20             ; + checksum: the same, and the turn is yours
WC_SNAP EQU     $40             ; + SNAPN bytes: be in this state
WC_DIFF EQU     $60             ; the putter's difficulty: bit 4 = A
WC_RESET EQU    $80             ; the next frame has RESET down: a rematch
WC_LEFT EQU     $A0             ; the relay's: the opponent has gone
WC_REQ  EQU     $C0             ; the watcher's: our states differ, send yours
WC_WANT EQU     $E0             ; the watcher's: I pressed RESET

CHKEVERY EQU    64              ; frames between checksums
PBTURN  EQU     14              ; frames buffered when a turn starts...
PBMID   EQU     8               ; ...and after running dry in one
WDMAX   EQU     200             ; 800 stalled frames, 13 s, and it is lost

; Bank 2's transport states.
NST_ST  EQU     $07
NS_IDLE EQU     0
NS_WACK EQU     1
NS_SACK EQU     2
NS_RACK EQU     3

; ---------------- the session's RAM ----------------
; Bank 0 runs before a match and after one, never during, so its cells are the
; game's. None of them is one of the netcode's: BENDED still reads those.
FNDEV   EQU     $80             ; a transaction's device, command, parameter
FNCMD   EQU     $81             ;   count (the tail's FNBEG reads them)
FNNPR   EQU     $82
FNTMO   EQU     $83             ; timeout in ~0.57 s quanta
FNCNT   EQU     $84
FNSEQ   EQU     $85
CSDLY   EQU     $86             ; a frame counter for the screens' waits
MFRAME  EQU     $87             ; frames, 16 bits
MFRAMEH EQU     $88
MTMP    EQU     $89
MTMP2   EQU     $8A
K36PAR  EQU     $8B             ; the 36-column kernel's frame parity
SAVSP   EQU     $8C             ; S, while the kernel owns it
SPTR    EQU     $8D             ; a string's address, 2 bytes
SNLEN   EQU     $8F             ; the opponent's name's length
SSCR    EQU     $90             ; which screen is up
SCOL    EQU     $91             ; SAY: the column the text starts at
SINK    EQU     $92             ; SAY: the ink, 0 = white
STIMER  EQU     $93             ; a screen's frame countdown

; ---------------- the session's protocol ----------------
; Framed: len (counting what follows), type, payload. After START the stream
; is the wire bytes above, both ways, unframed.
WT_HELLO EQU    $01             ; version, tv, name
WT_START EQU    $05             ; relay -> console: role, then the opponent
WPROTO  EQU     1               ; the protocol version HELLO declares

; Why a session or a match ended (SERR).
SE_NONE EQU     0
SE_LOST EQU     1               ; nothing for 13 s, or the relay hung up
SE_LEFT EQU     2               ; the opponent left
SE_NONET EQU    4               ; nothing to connect with, or it failed

; Bank 0's fixed entries.
B_COLD  EQU     $1000           ; power-on
B_LEAVE EQU     $1003           ; a match ended: SERR says why

; ---------------- the session's constants ----------------
MGAPPKEY EQU    30              ; $1E: the room's URL, written by the Lobby
AKNAMEK EQU     0               ; the FujiNet's username
PB_NAME EQU     5               ; FP_SEL0: path buffer 0, the username
PB_URL  EQU     6               ; FP_SEL1: path buffer 1, the room's URL
NAMEMIN EQU     2
NAMEMAX EQU     8
STARTLEN EQU    13              ; len, type, role, opponent(8), pad(2)
VSFRAMES EQU    120             ; the VS screen
QUANT   EQU     34              ; frames per FNTMO quantum (~0.57 s)
