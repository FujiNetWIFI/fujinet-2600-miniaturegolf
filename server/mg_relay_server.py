#!/usr/bin/env python3
"""mg_relay_server.py -- the relay for networked Atari 2600 Miniature Golf.

Port 9607. It pairs consoles and forwards bytes, and that is all the game
needs of it: whoever has the turn plays with no delay on their own console and
streams what they did, and the other console replays it. Nothing here has a
clock, and nothing here can slow a putt.

    frame := len(1) type(1) payload(len-1)      until START, then never again
    C->S  $01 HELLO   ver(1)=1, tv(1) 0=NTSC, name(0-8)
    S->C  $05 START   role(1) 0 = putts first, opp(8) pad(2)      -- 13 bytes

After START both directions are a stream of items:
    low nibble not 0   a run: bits 7-5 frames less one, bit 4 the button
                       (1 = up), bits 3-0 the stick (right left down up, 0 =
                       pushed)
    $00 CHECK c        the putter's checksum before the next frame
    $20 TURN c         the same, and the turn is the other console's
    $40 SNAP 41 bytes  the sender's whole state: take it
    $60 DIFF           bit 4: the putter's difficulty switch is A
    $80 RESET          the next frame has RESET down: a rematch
    $A0 LEFT           RELAY to console only: the opponent has gone
    $C0 REQ            the watcher's state differs: send a SNAP
    $E0 WANT           the watcher pressed RESET after the last hole

The relay follows the items for two reasons: the journal, and so that LEFT is
never put inside one (an item cut off by a console that went is filled out
with zeroes first). A LEFT from a console is dropped, not forwarded.

Usage: mg_relay_server.py [--port 9607] [--lobby-url ...]
"""

import argparse
import collections
import json
import selectors
import signal
import socket
import string
import threading
import time
import urllib.request

T_HELLO, T_START = 0x01, 0x05
WC_CHECK, WC_TURN, WC_SNAP, WC_RESET, WC_LEFT, WC_REQ = 0x00, 0x20, 0x40, 0x80, 0xA0, 0xC0
PROTO = 1
TV_NTSC = 0
SNAP_LEN = 41                # tools/mgstate.py's cells

MAX_TX_BACKLOG = 64 * 1024
MAX_CLIENTS = 64
MAX_CONNECTIONS_PER_IP = 8
HELLO_TIMEOUT = 60.0
# A console switched off says nothing: its FujiNet goes with it. Keepalives
# find it when we have nothing to send it, TCP_USER_TIMEOUT when we have.
KEEP_IDLE, KEEP_INTVL, KEEP_CNT, USER_TIMEOUT_MS = 5, 2, 3, 11000
STATS_INTERVAL = 60.0
NAME_OK = set(string.ascii_uppercase + string.digits)


def frame(ftype, payload=b""):
    body = bytes([ftype]) + payload
    return bytes([len(body)]) + body


def log(fmt, *a):
    print(("%s " % time.strftime("%H:%M:%S")) + (fmt % a if a else fmt), flush=True)


def clean_name(raw):
    """Upper case, A-Z0-9 only, 2-8 characters, or PLAYER. A FujiNet's
    username is whatever its owner typed; the relay is lenient, because a
    console turned away at the door for a lower-case letter is a console that
    plays alone and never knows why."""
    s = "".join(ch for ch in raw.decode("ascii", "replace").upper() if ch in NAME_OK)[:8]
    return s if len(s) >= 2 else "PLAYER"


class Client:
    def __init__(self, sock, addr):
        self.sock = sock
        self.addr = addr
        self.rx = bytearray()
        self.tx = bytearray()
        self.name = None
        self.match = None
        self.side = None
        self.need = 0               # bytes the item being received still wants
        self.count = collections.Counter()
        self.born = time.monotonic()

    def send(self, data):
        self.tx += data


class Match:
    def __init__(self, server, host, guest):
        self.srv = server
        self.pair = (host, guest)
        host.match = guest.match = self
        host.side, guest.side = 0, 1
        for me, them in ((host, guest), (guest, host)):
            me.send(frame(T_START, bytes([me.side]) + them.name.encode().ljust(8, b"\0") + b"\0\0"))
        log("match: %s (putts first) vs %s", host.name, guest.name)

    def forward(self, c, data):
        """One console's bytes to the other, following the items."""
        out = bytearray()
        for b in data:
            if c.need:
                c.need -= 1
                out.append(b)
                continue
            kind = b & 0xE0
            if b & 0x0F:
                c.count["frames"] += (b >> 5) + 1
            elif kind == WC_LEFT:
                continue                    # only the relay says so
            elif kind == WC_CHECK:
                c.count["checks"] += 1
                c.need = 1
            elif kind == WC_TURN:
                c.count["turns"] += 1
                c.need = 1
                log("%s: turn %d done, %d frames so far", c.name, c.count["turns"], c.count["frames"])
            elif kind == WC_SNAP:
                c.count["snaps"] += 1
                c.need = SNAP_LEN
            elif kind == WC_REQ:
                c.count["reqs"] += 1
                log("%s: states differ, asked for a snapshot", c.name)
            elif kind == WC_RESET:
                log("%s: a rematch", c.name)
            out.append(b)
        self.pair[1 - c.side].send(out)


class Server:
    def __init__(self, args):
        self.args = args
        self.sel = selectors.DefaultSelector()
        self.clients = {}
        self.waiting = []
        self.matches = []
        self.stats = collections.Counter()
        self.lobby = None
        self.lsock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.lsock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.lsock.bind((args.host, args.port))
        self.lsock.listen(8)
        self.lsock.setblocking(False)
        self.sel.register(self.lsock, selectors.EVENT_READ, None)
        log("listening on %s:%d", args.host, args.port)

    def accept(self):
        try:
            sock, addr = self.lsock.accept()
        except OSError:
            return
        if len(self.clients) >= MAX_CLIENTS or \
                sum(1 for c in self.clients.values() if c.addr[0] == addr[0]) >= MAX_CONNECTIONS_PER_IP:
            sock.close()
            return
        sock.setblocking(False)
        # Nagle off: a run held back waiting for company is a pause in the
        # watcher's picture.
        sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        sock.setsockopt(socket.SOL_SOCKET, socket.SO_KEEPALIVE, 1)
        sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_KEEPIDLE, KEEP_IDLE)
        sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_KEEPINTVL, KEEP_INTVL)
        sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_KEEPCNT, KEEP_CNT)
        sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_USER_TIMEOUT, USER_TIMEOUT_MS)
        c = Client(sock, addr)
        self.clients[sock] = c
        self.sel.register(sock, selectors.EVENT_READ, c)
        log("%s:%d connected", addr[0], addr[1])

    def service(self, c):
        if c.match is None and c.name is not None and c not in self.waiting:
            c.rx.clear()                    # its match is over; it is on its way out
        while c.rx and c.match is None:
            n = c.rx[0]
            if n < 1 or n > 200:
                log("%s: bad frame length %d, dropping", c.name or c.addr[0], n)
                self.drop(c)
                return
            if len(c.rx) < n + 1:
                return
            body = bytes(c.rx[1:n + 1])
            del c.rx[:n + 1]
            self.handle(c, body[0], body[1:])
            if c.sock not in self.clients:
                return
        if c.rx and c.match is not None:
            data = bytes(c.rx)
            c.rx.clear()
            c.match.forward(c, data)

    def handle(self, c, ftype, p):
        if ftype != T_HELLO or c.name is not None:
            return
        if len(p) < 2 or p[0] != PROTO or p[1] != TV_NTSC:
            log("%s: HELLO %s refused (version %d, NTSC only)", c.addr[0], p.hex(), PROTO)
            self.drop(c)
            return
        c.name = clean_name(p[2:])
        log("%s is %s", c.addr[0], c.name)
        self.waiting.append(c)
        # Oldest first; the console that waited is player 1 and putts first.
        while len(self.waiting) >= 2:
            host, guest = self.waiting.pop(0), self.waiting.pop(0)
            self.matches.append(Match(self, host, guest))
            self.stats["matches"] += 1
        self.lobby_update()

    def end_match(self, m, why):
        self.matches.remove(m)
        log("match over (%s): %s", why, "; ".join(
            "%s %s" % (c.name, " ".join("%s %d" % (k, c.count[k]) for k in
                       ("frames", "turns", "checks", "reqs", "snaps"))) for c in m.pair))
        for c in m.pair:
            c.match = None

    def drop(self, c):
        if c.sock not in self.clients:
            return
        if c in self.waiting:
            self.waiting.remove(c)
        m = c.match
        if m is not None:
            other = m.pair[1 - c.side]
            other.send(bytes(c.need) + bytes([WC_LEFT]))
            self.end_match(m, "%s left" % (c.name or "?"))
        try:
            self.sel.unregister(c.sock)
        except (KeyError, ValueError):
            pass
        c.sock.close()
        del self.clients[c.sock]
        log("%s disconnected", c.name or c.addr[0])
        self.lobby_update()

    def lobby_update(self):
        if self.lobby:
            self.lobby.update(sum(1 for c in self.clients.values() if c.name))

    def run(self):
        if self.args.lobby_url:
            self.lobby = LobbyPublisher(self.args)
            self.lobby.start()
        last_sweep = last_stats = time.monotonic()
        try:
            while True:
                now = time.monotonic()
                for key, mask in self.sel.select(timeout=1.0):
                    if key.data is None:
                        self.accept()
                        continue
                    c = key.data
                    if mask & selectors.EVENT_READ:
                        try:
                            data = c.sock.recv(4096)
                        except OSError:
                            data = b""
                        if not data:
                            self.drop(c)
                            continue
                        c.rx += data
                        self.service(c)
                now = time.monotonic()
                for c in list(self.clients.values()):
                    self.flush(c)
                if now - last_sweep > 5.0:
                    for c in list(self.clients.values()):
                        if c.name is None and now - c.born > HELLO_TIMEOUT:
                            self.drop(c)
                    last_sweep = now
                if now - last_stats > STATS_INTERVAL:
                    log("stats %s", dict(self.stats))
                    last_stats = now
        except KeyboardInterrupt:
            log("shutting down")
        finally:
            if self.lobby:
                self.lobby.shutdown()

    def flush(self, c):
        if c.tx:
            try:
                sent = c.sock.send(c.tx)
                del c.tx[:sent]
            except BlockingIOError:
                pass
            except OSError:
                self.drop(c)
                return
            if len(c.tx) > MAX_TX_BACKLOG:
                log("%s: %d bytes backed up, dropping", c.name or "?", len(c.tx))
                self.drop(c)
                return
        want = selectors.EVENT_READ | (selectors.EVENT_WRITE if c.tx else 0)
        try:
            self.sel.modify(c.sock, want, c)
        except (KeyError, ValueError):
            pass


class LobbyPublisher(threading.Thread):
    """The room on the FujiNet Lobby: a POST on every change, a keepalive every
    five minutes (the Lobby has no expiry), and "offline" on the way out. The
    platform is "atari2600", which the Lobby matches exactly."""

    KEEPALIVE = 300.0

    def __init__(self, args):
        super().__init__(daemon=True)
        self.url = args.lobby_url
        self.cv = threading.Condition()
        self.stop = threading.Event()
        self.dirty = True
        self.payload = {
            "game": args.game_name, "appkey": args.lobby_appkey,
            "server": args.server_name, "region": args.region,
            "serverurl": args.lobby_serverurl, "status": "online",
            "maxplayers": 2, "curplayers": 0,
            "clients": [{"platform": "atari2600", "url": args.lobby_client_url}],
        }

    def update(self, curplayers):
        with self.cv:
            self.payload["curplayers"] = curplayers
            self.dirty = True
            self.cv.notify()

    def run(self):
        while not self.stop.is_set():
            with self.cv:
                if not self.dirty:
                    self.cv.wait(self.KEEPALIVE)
                self.dirty = False
                body = json.dumps(self.payload).encode()
            self.post(body)
            self.stop.wait(1.0)

    def post(self, body):
        req = urllib.request.Request(self.url, data=body,
                                     headers={"Content-Type": "application/json"})
        try:
            with urllib.request.urlopen(req, timeout=10) as r:
                r.read()
        except OSError as e:
            log("lobby: POST failed (%s)", e)

    def shutdown(self):
        with self.cv:
            self.payload["status"] = "offline"
            body = json.dumps(self.payload).encode()
        self.stop.set()
        with self.cv:
            self.cv.notify()
        self.join(timeout=12)
        self.post(body)
        log("lobby: published offline")


def parse_args(argv=None):
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="0.0.0.0")
    ap.add_argument("--port", type=int, default=9607)
    ap.add_argument("--lobby-url", default="")
    ap.add_argument("--lobby-appkey", type=int, default=30)
    ap.add_argument("--lobby-serverurl", default="TCP://fujinet.online:9607/")
    ap.add_argument("--lobby-client-url",
                    default="tnfs://apps.irata.online/ATARI-2600/FUJINET/MiniatureGolf.bin")
    ap.add_argument("--game-name", default="Miniature Golf")
    ap.add_argument("--server-name", default="Miniature Golf Netplay")
    ap.add_argument("--region", default="us")
    return ap.parse_args(argv)


def main():
    def on_term(signum, frame_):
        raise KeyboardInterrupt
    signal.signal(signal.SIGTERM, on_term)
    Server(parse_args()).run()


if __name__ == "__main__":
    main()
