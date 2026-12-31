; mgnet.asm -- bank 2: what happens between one frame of the game and the next.
;
; Bank 1 jumps here from its two timer waits, at the end of the overscan and at
; the end of the vblank, and this bank spends that time and then waits the
; timer out as stock did, so no scanline moves.
;
; ONLY ONE PLAYER EVER HAS THE STICK, and that is the whole design. The console
; whose turn it is PUTS: it samples its own stick, runs the frame at once, and
; sends what it did as runs of frames. The other console WATCHES: it replays
; those runs a few frames behind. The putter waits for nothing, so the network
; cannot slow a putt; a late packet pauses only the watcher's picture.
;
;   BOUND, once a frame in the overscan, decides the NEXT frame: its input, or
;     a STALL. A stall frame skips the logic, the club and the sounds and draws
;     the last picture again, so the collision latches the logic reads next are
;     the ones it would have had.
;   NWAIT, in both bands, steps the transport: one transaction at a time.
;
; When the hole is done and its sound has played out, the putter sends TURN with
; a checksum of the state and becomes the watcher. The other console reaches
; TURN in its replay, compares, and is live from the very next frame.

        CPU     6502
        INCLUDE "vcs.inc"
        INCLUDE "fujinet.inc"
        INCLUDE "cfg.inc"
        INCLUDE "mgdefs.inc"
        INCLUDE "tail.inc"
        INCLUDE "snaptx.inc"

; TIM64T ticks a transport step needs before it starts: the worst step, the
; snapshot's WRITE, is about 450 cycles, and 9 ticks is 576.
GATE    EQU     9

        ORG     $1000
        jmp     NETOS           ; N_OS
        jmp     NETVB           ; N_VB

; ===========================================================================
NETOS:  jsr     BOUND
        IF      MGSOLO=0
        jsr     NWAIT
        ENDIF
OSW:    bit     TIMINT          ; (never past it: GATE sees to that, but a
        bmi     OSW1            ;   wrapped INTIM would hang a frame)
        lda     INTIM
        bne     OSW
OSW1:   jmp     TOTOP

NETVB:
        IF      MGSOLO=0
        jsr     NWAIT
        ENDIF
VBW:    bit     TIMINT
        bmi     VBW1
        lda     INTIM
        bne     VBW
VBW1:   jmp     TOVBRET

; ===========================================================================
; BOUND
; ===========================================================================
BOUND:  lda     SERR
        beq     BO1
        jmp     TOBOOTL         ; it is over: bank 0 says why
BO1:    lda     FLG
        and     #(~F_STALL)&$FF
        sta     FLG
        lda     WSWB            ; RESET is down for one frame at a time
        ora     #$01
        sta     WSWB
        bit     FLG
        bvs     LIVE
        jmp     WATCH

; ---------------------------------------------------------------------------
; LIVE -- our turn. The next frame runs unless the ring has no room for what it
; could add (a run, a checksum, a RESET, a run: five bytes), or our state is
; waiting to be sent, which it must stand still for.
LIVE:   lda     FLG
        and     #F_SNAP
        bne     LSTALL
        lda     RN
        cmp     #RINGSZ-4
        bcs     LSTALL
        lda     FLG2
        and     #G_SNQ
        beq     LV1
        jsr     SNAPME
LSTALL: jmp     STALL

LV1:    jsr     OWNER
        cmp     SROLE
        beq     LV2
; The hole is done and the turn has passed. The sound it made belongs to this
; console's player too, so the match goes on, hands off, until it is over.
        lda     $BB
        ora     $BD
        ora     $BE
        ora     $BF
        beq     LTURN
        lda     #IN_IDLE
        bne     LV6
LTURN:  jsr     FLUSH
        lda     #WC_TURN
        jsr     PUTCRC
        lda     FLG
        and     #(~F_LIVE)&$FF
        sta     FLG
        lda     #PBTURN
        jsr     REBUF
        jmp     STALL

LV2:    inc     CHKT
        lda     CHKT
        cmp     #CHKEVERY
        bcc     LV3
        lda     #0
        sta     CHKT
        jsr     FLUSH
        lda     #WC_CHECK
        jsr     PUTCRC
; A rematch, from either console's RESET, once the game is over ($80 = $FF).
LV3:    bit     $80
        bpl     LV4
        jsr     RSTSW
        lda     FLG2
        and     #G_RST
        beq     LV4
        eor     FLG2
        sta     FLG2
        jsr     FLUSH
        lda     #WC_RESET
        jsr     PUT
        dec     WSWB            ; bit 0 was just set: now it is down
; The stick and the button, into the wire's five bits. Opposite directions
; together (a worn pad, a keyboard) are neither: 0000 must never be a stick.
LV4:    lda     SWCHA
        lsr     a
        lsr     a
        lsr     a
        lsr     a
        tax
        and     #$03
        bne     LV5
        txa
        ora     #$03
        tax
LV5:    txa
        and     #$0C
        bne     LV5A
        txa
        ora     #$0C
        tax
LV5A:   txa
        bit     INPT4
        bpl     LV6
        ora     #$10
; A = the frame's input. One more frame of the run, or the first of another.
LV6:    cmp     RCUR
        beq     LV7
        sta     T1
        jsr     FLUSH
        lda     T1
        sta     RCUR
LV7:    inc     RRUN
        lda     RRUN
        cmp     #8
        bcc     RUN
        jsr     FLUSH           ; as long as a run can be
; falls into RUN

; RUN -- the next frame runs, on RCUR.
RUN:    lda     RCUR
        and     #$0F
        sta     T0
        asl     a
        asl     a
        asl     a
        asl     a
        ora     T0
        sta     WSTK
        lda     RCUR
        asl     a
        asl     a
        asl     a
        and     #$80
        sta     WFIR
        sta     WFIR1
        lda     #0
        sta     WDOG
        lda     #9              ; the volume the game sets once and leaves
        bne     SETVOL

; STALL -- the next frame is a stall, silent, and counts toward giving up.
STALL:  lda     FLG
        ora     #F_STALL
        sta     FLG
        lda     $81
        and     #3
        bne     STAL1
        inc     WDOG
        lda     WDOG
        cmp     #WDMAX
        bcc     STAL1
        lda     #SE_LOST
        sta     SERR
STAL1:  lda     #0
SETVOL: sta     AUDV0
        sta     AUDV1
        rts

; ---------------------------------------------------------------------------
; WATCH -- the other player's turn, or our own the moment it is handed over.
WATCH:  lda     FLG
        and     #F_RTX
        beq     WA1
        lda     RN              ; our last bytes are still going out
        bne     WSTALL
        lda     FLG
        and     #(~F_RTX)&$FF
        sta     FLG             ; the ring is for receiving now
WA1:    lda     FLG
        and     #F_SNAP
        bne     WSTALL
        lda     FLG2
        and     #G_SNQ
        beq     WA2
        jsr     SNAPME
WSTALL: jmp     STALL

WA2:    lda     FLG
        and     #F_SRX
        beq     WA3
        jmp     SNPOP
WA3:    lda     FLG
        and     #F_TURNP|F_REQ
        cmp     #F_TURNP
        beq     GOLIVE

        bit     $80             ; the game is over, and it is the other
        bpl     WA4             ;   console that runs it: ask it for a rematch
        jsr     RSTSW
        lda     FLG2
        and     #G_RST
        beq     WA4
        eor     FLG2
        sta     FLG2
        lda     #WC_WANT
        sta     CTLB

WA4:    lda     RRUN
        beq     WA5
        dec     RRUN
        jmp     RUN

WA5:    lda     FLG2
        and     #G_BUF
        beq     WNEXT
        lda     RN              ; the wait starts with the first byte
        beq     WSTALL
        inc     PBT
        lda     PBT
        cmp     PBN
        bcc     WSTALL
        lda     FLG2
        and     #(~G_BUF)&$FF
        sta     FLG2

; The next byte of the stream.
WNEXT:  lda     RN
        beq     WDRY
        ldx     RH
        lda     RING,x
        tax
        and     #$0F
        beq     WCTL
        jsr     GET
        tax
        and     #$1F
        sta     RCUR
        txa
        lsr     a
        lsr     a
        lsr     a
        lsr     a
        lsr     a
        sta     RRUN            ; the run less this frame
        jmp     RUN
WDRY:   lda     #PBMID
        jsr     REBUF
        jmp     STALL

; GOLIVE -- the turn is ours and the states agree. Our difficulty goes first,
; and holds for the turn.
GOLIVE: lda     #F_LIVE|F_RTX
        sta     FLG
        lda     #0
        sta     RH
        sta     RN
        sta     RRUN
        sta     CHKT
        lda     #IN_IDLE
        sta     RCUR
        lda     SWCHB           ; bit 6, the left difficulty, into bit 4
        lsr     a
        lsr     a
        and     #$10
        ora     #WC_DIFF
        jsr     PUT
        jsr     SETDIF
        jmp     LV1

; A control byte, X. Those with a byte behind them wait until it is here.
WCTL:   txa
        and     #$E0
        cmp     #WC_DIFF
        bne     WC1
        jsr     GET
        jsr     SETDIF
        jmp     WNEXT
WC1:    cmp     #WC_RESET
        bne     WC2
        lda     RN
        cmp     #2
        bcc     WCST            ; the run RESET is down for is not here yet
        jsr     GET
        dec     WSWB
        jmp     WNEXT
WC2:    cmp     #WC_SNAP
        bne     WC3
        jsr     GET
        lda     #0
        sta     SNPI
        lda     FLG
        ora     #F_SRX
        sta     FLG
        jmp     SNPOP
WC3:    cmp     #WC_LEFT
        bne     WC4
        lda     #SE_LEFT
        sta     SERR
        bne     WCST
WC4:    cmp     #WC_REQ
        bne     WC5
        jsr     GET
        jsr     SNAPME
WCST:   jmp     STALL
WC5:    cmp     #WC_WANT
        bne     WC6
        jsr     GET             ; (a RESET that crossed the hand-over)
        jmp     WNEXT
; CHECK or TURN: our checksum against the putter's.
WC6:    lda     RN
        cmp     #2
        bcc     WCST
        jsr     GET
        cmp     #WC_TURN
        bne     WC7
        lda     FLG
        ora     #F_TURNP
        sta     FLG
WC7:    jsr     GET
        sta     T1
        jsr     CRCA
        cmp     T1
        beq     WC8
        lda     FLG
        and     #F_REQ
        bne     WC8             ; asked already; it is on its way
        inc     FLG             ; F_REQ
        lda     #WC_REQ
        sta     CTLB
WC8:    jmp     WA3             ; TURN with the states agreeing: live, now

; ---------------------------------------------------------------------------
; SNPOP -- a snapshot, out of the ring into the cells it came from, as it
; arrives. The frame after the last byte is a stall too: it draws the new state
; and leaves its collisions in the latches.
SNPOP:  ldx     SNPI
SP1:    stx     SNPI
        lda     RN
        beq     SP9
        jsr     GET
        ldx     SNPI
        ldy     SNAPC,x
        sta     $0000,y
        inx
        cpx     #SNAPN
        bne     SP1
        lda     FLG
        and     #(~(F_SRX|F_REQ))&$FF
        sta     FLG
        lda     #0
        sta     RRUN
SP9:    jmp     STALL

; ---------------------------------------------------------------------------
; Small routines. PUT and GET keep Y; GET returns the byte in A, flags on it.

; SNAPME -- our state is to be sent: end the run, and stand still.
SNAPME: lda     FLG2
        and     #(~G_SNQ)&$FF
        sta     FLG2
        lda     FLG
        ora     #F_SNAP
        sta     FLG
        and     #F_LIVE
        bne     FLUSH
        rts

; FLUSH -- the run so far, if there is one, into the ring.
FLUSH:  ldx     RRUN
        beq     FL9
        dex
        txa
        asl     a
        asl     a
        asl     a
        asl     a
        asl     a
        ora     RCUR
        ldx     #0
        stx     RRUN
; PUT -- A into the ring. The callers know there is room.
PUT:    pha
        lda     RH
        clc
        adc     RN
        and     #RINGSZ-1
        tax
        pla
        sta     RING,x
        inc     RN
FL9:    rts

; PUTCRC -- control A, then the checksum of the state as it stands.
PUTCRC: jsr     PUT
        jsr     CRCA
        jmp     PUT

GET:    ldx     RH
        lda     RING,x
        pha
        inx
        txa
        and     #RINGSZ-1
        sta     RH
        dec     RN
        pla
        rts

; REBUF -- play nothing more until A frames after the next byte comes.
REBUF:  sta     PBN
        lda     #0
        sta     PBT
        lda     FLG2
        ora     #G_BUF
        sta     FLG2
        rts

; OWNER -- whose turn it is, in A: $91's, or the host's once the game is over.
OWNER:  lda     $91
        bit     $80
        bpl     OW1
        lda     #0
OW1:    rts

; SETDIF -- the difficulty in A's bit 4, for both of WSWB's switches: the game
; reads the one of the player whose turn it is.
SETDIF: and     #$10
        beq     SD1
        lda     #$C0
SD1:    ora     #$3F
        sta     WSWB
        rts

; RSTSW -- G_RST on the RESET switch's way down.
RSTSW:  lda     SWCHB
        lsr     a
        lda     FLG2
        bcs     RS2
        and     #G_SEEN
        bne     RS9
        lda     FLG2
        ora     #G_SEEN|G_RST
        bne     RS3
RS2:    and     #(~G_SEEN)&$FF
RS3:    sta     FLG2
RS9:    rts

CRCA:
        INCLUDE "crc.inc"
        rts

        IF      MGSOLO=0
; ===========================================================================
; The transport.
; ===========================================================================
; RW reg -- register reg = A: arm (data ignored), then commit.
RW      MACRO   reg
        sta     FNRSEL+reg
        sta     FNCMT
        ENDM

; BEGIN cmd,npar -- device N1:, the command, the parameter count, TX rewound.
BEGIN   MACRO   cmd,npar
        lda     #NETDEV
        RW      FR_DEV
        lda     #cmd
        RW      FR_CMD
        lda     #npar
        RW      FR_NPAR
        lda     #0
        RW      FR_DRST
        ENDM

; NWAIT -- steps while the band lasts. The band's EXPIRY is tested before its
; value: past the underflow INTIM reads large again, and a large INTIM is
; exactly what this loop treats as room.
NWAIT:  bit     TIMINT
        bmi     NW9
        lda     INTIM
        cmp     #GATE
        bcc     NW9
        jsr     NSTEP
        jmp     NWAIT
NW9:    rts

; LAUNCH -- go to state A and commit the transaction. The sequence number is
; the CARTRIDGE'S ACKSEQ + 1, never a counter of ours: a console RESET does not
; reset the cartridge.
LAUNCH: sta     NST
        lda     FNACKS
        clc
        adc     #1
        bne     LA1
        lda     #1              ; 0 is "never used"
LA1:    sta     NSEQ
        RW      FR_SEQ
LADONE: rts

; NSTEP -- one bounded step.
NSTEP:  lda     NST
        beq     NSIDLE
; An answer. ACKSEQ is published last, after the reply, its length and the
; error, so a match means all of it is readable.
        lda     FNACKS
NSCMP:  cmp     NSEQ            ; (the probe's CARTLAG hides answers here)
        beq     NS1
        rts
NS1:    ldx     NST
        lda     #NS_IDLE
        sta     NST
        lda     FNERR
        beq     NS2
        lda     #0              ; a step that failed: forget what we thought
        sta     RXAV            ;   was waiting; what was being sent still is
        rts
NS2:    cpx     #NS_SACK
        bcc     NSWACK
        bne     NS3
        jmp     NSSACK
NS3:    jmp     NSRACK

; The WRITE landed: what it carried is gone.
NSWACK: bit     NSENT
        bmi     NWA2
        bvs     NWA3
        lda     RH
        clc
        adc     NSENT
        and     #RINGSZ-1
        sta     RH
        lda     RN
        sec
        sbc     NSENT
        sta     RN
        rts
NWA2:   lda     FLG
        and     #(~F_SNAP)&$FF
        sta     FLG
        rts
NWA3:   lda     #0
        sta     CTLB
        rts

; ---------------------------------------------------------------------------
; IDLE -- what next. Our own bytes first, in order: the ring, then the state
; behind it, then a control byte. Then read.
NSIDLE: lda     FLG
        and     #F_RTX
        beq     NI1
        lda     RN
        beq     NI1
        jmp     NIRING
NI1:    lda     FLG
        and     #F_SNAP
        beq     NI2
        jmp     NISNAP
NI2:    lda     CTLB
        beq     NI3
        jmp     NICTL
NI3:    lda     RXAV
        beq     NISTAT
; READ what is known to be waiting: at most 8, and while watching no more than
; the ring has room for. While the ring is ours to send from, the only bytes
; that come are controls, and they go straight to work.
        lda     FLG
        and     #F_RTX
        bne     NI4
        lda     #RINGSZ
        sec
        sbc     RN
        beq     NI9
        cmp     #8
        bcc     NI5
NI4:    lda     #8
NI5:    cmp     RXAV
        bcc     NI6
        lda     RXAV
NI6:    sta     T0
        BEGIN   NCREAD,1
        lda     #2
        sta     FNTX
        lda     T0
        sta     FNTX
        lda     #0
        sta     FNTX
        lda     #NS_RACK
        jmp     LAUNCH
NI9:    rts

; STATUS: every third frame while watching, twice a second while putting.
NISTAT: ldx     #3
        bit     FLG
        bvc     NT1
        ldx     #30
NT1:    stx     T0
        lda     $81
        sec
        sbc     POLL
        cmp     T0
        bcc     NI9
        lda     $81
        sta     POLL
        BEGIN   NCSTAT,2
        lda     #1              ; parameters (1, 0), each a size and a value
        sta     FNTX
        sta     FNTX
        sta     FNTX
        lda     #0
        sta     FNTX
        lda     #NS_SACK
        jmp     LAUNCH

; WRITE up to eight bytes of the ring.
NIRING: cmp     #8
        bcc     NIG1
        lda     #8
NIG1:   sta     NSENT
        jsr     WBEGIN
        ldy     NSENT
        ldx     RH
NIG2:   lda     RING,x
        sta     FNTX
        inx
        txa
        and     #RINGSZ-1
        tax
        dey
        bne     NIG2
WLAUNCH: lda    #NS_WACK
        jmp     LAUNCH

; WRITE our state, all of it in this one step, so it is one frame's.
NISNAP: lda     #NSENT_SNAP
        sta     NSENT
        lda     #SNAPN+1
        jsr     WBEGIN
        lda     #WC_SNAP
        sta     FNTX
        SNAPTX
        jmp     WLAUNCH

NICTL:  lda     #NSENT_CTL
        sta     NSENT
        lda     #1
        jsr     WBEGIN
        lda     CTLB
        sta     FNTX
        jmp     WLAUNCH

; WBEGIN -- a WRITE of A bytes, up to its data.
WBEGIN: sta     T0
        BEGIN   NCWRITE,1
        lda     #2
        sta     FNTX
        lda     T0
        sta     FNTX
        lda     #0
        sta     FNTX
        rts

; ---------------------------------------------------------------------------
NSSACK: lda     FNRPLY+NSDEVST  ; nDevStatus_t: SUCCESS is 1
        cmp     #1
        bne     NSA9
        lda     FNRPLY+NSAVHI
        beq     NSA1
        lda     #$FF
        bne     NSA2
NSA1:   lda     FNRPLY+NSAVLO
NSA2:   sta     RXAV
        bne     NSA9
        lda     FNRPLY+NSCONN
        bne     NSA9
; The relay hung up and nothing more will come. While watching, play out what
; is here first: the last byte may say why.
        bit     FLG
        bvs     NSA3
        lda     RN
        bne     NSA9
NSA3:   lda     #SE_LOST
        sta     SERR
NSA9:   rts

; The READ: into the ring, or, while the ring is ours to send from, straight
; to work.
NSRACK: lda     FNRXLO
        cmp     #9
        bcc     NR1
        lda     #0              ; more than was asked for: not an answer
NR1:    sta     T1
        lda     RXAV
        sec
        sbc     T1
        bcs     NR2
        lda     #0
NR2:    sta     RXAV
        lda     T1
        bne     NR3
        sta     RXAV
        rts
NR3:    ldy     #0
NR4:    lda     FNRPLY,y
        sta     T0
        lda     FLG
        and     #F_RTX
        bne     NR5
        lda     T0
        jsr     PUT
        jmp     NR9
NR5:    lda     T0
        and     #$EF
        cmp     #WC_REQ
        bne     NR6
        lda     #G_SNQ
        bne     NR7
NR6:    cmp     #WC_WANT
        bne     NR8
        bit     $80             ; a rematch only once the game is over
        bpl     NR9
        lda     #G_RST
NR7:    ora     FLG2
        sta     FLG2
        bne     NR9
NR8:    cmp     #WC_LEFT
        bne     NR9
        lda     #SE_LEFT
        sta     SERR
NR9:    iny
        cpy     T1
        bne     NR4
        rts
        ENDIF   ; MGSOLO=0

; ===========================================================================
        INCLUDE "snap.inc"

        IF      * > $17FF
        FATAL   "bank 2 is full"
        ENDIF
        END
