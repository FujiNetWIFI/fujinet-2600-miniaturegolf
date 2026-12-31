# How Miniature Golf was networked

## The idea

Only one player has the stick at a time, there is no random number, and the
game's state moves only with the frame. So the console whose turn it is runs
stock, with no delay, and streams what its stick did; the other replays it.
Nothing is in lockstep and nothing waits on a round trip. (Basketball's relay
clocks both consoles; that would have put 130-200 ms on every putt.)

## The image

16K FUJI: bank 0 the session and its 36-column screens, bank 1 the patched
game, bank 2 the network, bank 3 the stock game for local play (its address
bytes $Fx read $1x, the same place to a 6507), 4-6 spare, and the fixed tail.

`tools/patches.py` has every change, 24 bytes in bank 1. None moves an address:

- the stick, both reads of the button, RESET/SELECT and the two difficulty
  reads come from RAM cells;
- the two INTIM spins jump to bank 2, which spends the time and waits the timer
  out itself, so every frame is stock's 262 lines;
- two forks let a frame be a **stall**: no logic, no club, no sound, and the
  same picture again. It has to be redrawn: the logic reads the TIA's collision
  latches, and the redraw leaves them as they were.

The game uses $80-$C1 and six bytes of stack. The network has $C2-$F3.

## The wire

HELLO and START are framed; after START both ways are raw bytes
(`src/mgdefs.inc`, and the relay's docstring).

- **A run:** three bits of frames less one, the button, four bits of stick. A
  stick left alone costs 7.5 bytes a second.
- **Controls** have a low nibble of 0, which no run has: opposite directions
  are made neither before they are sent, or a keyboard could forge a control.
- **CHECK** every 64 frames and **TURN** at the hand-over carry a checksum of 41
  cells (`tools/mgstate.py` says which, and why not the rest).

The watcher buffers 14 frames at the start of a turn, 8 after running dry.
Sending and receiving never overlap, so one 16-byte ring does both.

## The hand-over

The stock game moves $91 to the other player the moment the ball drops, with
the sound still playing. The putter plays the sound out hands off, then sends
TURN and becomes the watcher. The other console, on reaching TURN in its
replay, compares checksums and is live from the next frame. If they differ it
asks for a snapshot first, so nobody ever putts from a wrong state.

At game over ($80 = $FF) the turn is player 1's, whose console runs the attract
colours and takes RESET from either side.

## Repair

The watcher asks (REQ), the putter ends its run, stands still for the frame or
two its WRITE takes, and sends the 41 cells in the stream. The watcher reaches
them exactly where they belong, and draws one stall frame to put their
collisions in the latches.

## The gates

`make ladder`. The probe steps the Go desktop's Stella core an instruction at a
time and compares PCs, rather than stopping in Stella's debugger: a stop costs
28 ms, and a run took a hundred times as long.

| Gate | What it proves |
|---|---|
| `verify-org` | the disassembly rebuilds the dump byte for byte |
| `solo` | `test/rec/nine.in`, a nine-hole game recorded on stock, replays through both roles with up to 98% of deliveries withheld: 0 of 45,414 frames differ |
| `local` | bank 3 alone leaves stock's RAM on every frame |
| `game`, `wan` | the nine holes over the relay, LAN, 20 ms, 40 ms, and 200 ms hiccups: no putter stall, no repair, both consoles stock's |
| `slow` | the same with a cartridge that answers after 15 ms |
| `faults` | repairs in mid-turn and at the hand-over, either player gone, power off, rematches, the switches |
| `screens` | every way through the session, every frame's length |
| `server-diff` | the C relay's bytes and journal are the Python's |

The live gates cut the game into parts of under a minute (`tools/parts.py`) and
play them side by side, each from a frame with the ball at rest. A part that
starts on player 2's turn must also start on an idle stick: player 1's console
runs that one frame before it can hand the turn over.

One frame is not 262 lines each time a match ends (261) or local play starts
(261 and 264, the second stock's own cold start). The screen is black in both.

## Traps

- **What attract leaves behind.** Stock carries $A5-$A8 and $AB out of the
  attract screen into a game; a match starts them at 0 on both consoles.
  Comparing against a stock recording means starting from its cells.
- **TURN before the LEFT.** The relay fills out an item cut short by a dropped
  console before it says LEFT, or LEFT would be read as a cell.
- **One row a frame.** Two rows of text in one overscan is a 271-line frame, and
  so is re-arming the overscan timer part of the way through it. Clearing RAM
  takes 30 lines: it runs inside a black frame of its own.
- **A console switched off says nothing.** Its FujiNet goes with it. The relay
  uses keepalives and TCP_USER_TIMEOUT.
