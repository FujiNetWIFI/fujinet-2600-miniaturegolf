# Networked Miniature Golf for the FujiNet 2600 cartridge.
#
#   make                 the client, build/minigolf.bin
#   make ladder          every gate, a few minutes in all
#
# The gates run the Go 2600 desktop's Stella core (emu/stella/mgprobe), one
# instruction at a time, so every frame is seen. Never MAME (its TIA mis-draws
# the k36 kernel). The live ones are real time and split into parts that run
# side by side; none of them ever talks to fujinet.online.

SCR  ?= build/scr
W20  := delay 20ms 5ms
W40  := delay 40ms 10ms
wan   = DOWN1="$(1)" UP1="$(1)" DOWN2="$(1)" UP2="$(1)"

.PHONY: all verify-org solo local game wan slow screens faults relay server-diff ladder clean

all:
	./build.sh

verify-org:
	./build.sh verify-org

build/mgprobe: emu/stella/mgprobe.c emu/stella/mgengine.h emu/stella/mgbot.h tools/mgstate.py src/mgdefs.inc
	emu/stella/build.sh mgprobe

# solo: a recorded nine-hole game through both consoles' ROMs, frames held at
# random, every state cell against stock's on every frame. No network.
solo: build/mgprobe
	./build.sh solo0
	./build.sh solo1
	test/solo.sh

local: all solo
	test/local.sh

# game: the nine holes, two consoles, over the relay. wan: the link profiles.
game: all build/mgprobe relay
	test/game.sh $(SCR)/lan

wan: all build/mgprobe relay
	$(call wan,$(W20)) test/game.sh $(SCR)/wan20 & \
	$(call wan,$(W40)) test/game.sh $(SCR)/wan40 & \
	$(call wan,$(W20)) HICCUP=200,10 test/game.sh $(SCR)/hiccup & wait

# slow: a cartridge that answers 15 ms after it is asked, on the 40 ms link.
slow: all build/mgprobe relay
	$(call wan,$(W40)) CARTLAG=15000 test/game.sh $(SCR)/slow

screens: all build/mgprobe relay
	test/screens.sh $(SCR)/screens

faults: all build/mgprobe relay
	test/faults.sh $(SCR)/faults

# The C relay, warnings as errors; server-diff holds it to the Python one.
relay:
	$(MAKE) -C server/c strict

server-diff: relay
	unshare -rn bash -c 'ip link set lo up; python3 tools/server_diff.py'

ladder:
	$(MAKE) verify-org solo local server-diff
	$(MAKE) game
	$(MAKE) wan
	$(MAKE) slow
	$(MAKE) faults screens

clean:
	rm -rf build
