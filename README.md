# Miniature Golf, networked, for the FujiNet 2600 cartridge

Atari's Miniature Golf, the two-player game, with each player at their own 2600
and FujiNet. The game is the cartridge's own code; only where it reads its
inputs, and where it waits out its frame, have changed.

## Playing

- Pick **Miniature Golf** in the FujiNet Lobby, or boot `MiniatureGolf.bin`.
  The cartridge connects, says **WAITING FOR AN OPPONENT**, and pairs you with
  the next player who arrives.
- Whoever waited is player 1 and putts first. Player 1 finishes the hole, then
  player 2 plays it, as on one console.
- **Your putts have no network delay.** On your turn the game runs on your
  console as it always did. Your opponent watches, about a quarter of a second
  behind.
- When the turn changes hands there is a pause of about half a second at the
  tee.
- Plug your joystick into the **left** port, whichever player you are.
- Your **left difficulty switch** counts for your own turns. It is read as each
  turn starts. The colour switch is your own too.
- **RESET** starts a rematch, from either console, once the ninth hole is done.
  Before that it does nothing, and SELECT does nothing.
- There is no shot clock.
- If your opponent leaves, **FIRE** finds another and **RESET** plays alone.
  **RESET** on the waiting screen also plays alone, and so does a cartridge
  with no network: that is the stock game, untouched.

If a connection hiccups, only the watcher's picture pauses. If the two consoles
ever disagree, the watcher's takes the putter's game, and play goes on.

**Known limit:** if your own network dies in the middle of your turn, your
console may not notice until the turn is over. Your opponent is told within
about 15 seconds.

NTSC only. **Needs** FujiNet firmware with the 36-column text kernel, or the Go
2600 desktop v0.13.0 or later.

## Building

```
./build.sh verify-org    # the disassembly, proved against the dump
./build.sh               # build/minigolf.bin (16K)
make ladder              # the gates: see PORTING.md
```

You need:
- the cartridge dump in `rom/` (see `rom/README.md`);
- DiStella (`~/Workspace/distella`);
- Macroassembler AS (`~/asl`);
- fujinet-firmware (`~/Workspace/fujinet-firmware`);
- for the gates, a built `fujinet-go-atari2600-desktop`.

## The relay

`server/mg_relay_server.py` is the reference and `server/c/mg-relay`
(`make relay`) the one to deploy; `server/mg-relay.service` has the install
lines. Port 9607, Lobby appkey 30 ($1E).

To play on your own network, run it there and bake its address in:

```
server/c/mg-relay --port 9607
ENDPOINT="TCP://192.168.1.10:9607/" ./build.sh
```

The build that ships is `ENDPOINT="TCP://fujinet.online:9607/" ./build.sh`;
without it the address is 127.0.0.1. A room chosen in the Lobby is kept in the appkey and overrides `ENDPOINT`.
