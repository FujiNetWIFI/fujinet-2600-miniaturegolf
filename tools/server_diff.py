#!/usr/bin/env python3
"""server_diff.py -- the Python relay and the C relay, held to the same wire
and the same journal. One scripted session is played against each: a refused
HELLO, two names to clean, runs both ways, items split across packets, a
snapshot, a forged LEFT (dropped), a rematch, and a console that goes in the
middle of a snapshot (filled out with zeroes, then LEFT). What the relay sent
each console, and what it logged, must be equal and as expected.

usage: server_diff.py [--port 9690]    (make server-diff runs it in a network
       namespace)"""
import os
import re
import socket
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__)) + "/.."
PORT = int(sys.argv[sys.argv.index("--port") + 1]) if "--port" in sys.argv else 9690
SNAP = bytes([0x40]) + bytes(range(0xA0, 0xA0 + 41))    # its cells look like controls


def connect():
    s = socket.create_connection(("127.0.0.1", PORT))
    s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
    return s


def hello(name, ver=1):
    return connect_raw(bytes([3 + len(name), 0x01, ver, 0]) + name)


def connect_raw(data):
    s = connect()
    s.sendall(data)
    return s


def drain(s):
    out = b""
    s.settimeout(0.3)
    try:
        while True:
            d = s.recv(4096)
            if not d:
                return out + b"<eof>"
            out += d
    except (socket.timeout, ConnectionResetError):
        return out


def session(cmd):
    p = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    for _ in range(100):
        try:
            connect().close()
            break
        except OSError:
            time.sleep(0.05)
    time.sleep(0.2)
    refused = drain(hello(b"OLD", ver=9))
    a = hello(b"hosty-1!")
    time.sleep(0.2)
    b = hello(b"x")                             # one letter: PLAYER
    time.sleep(0.2)
    sent_a = [bytes([0x60, 0xFF, 0x17, 0x00]), bytes([0x5A, 0x1F]), bytes([0xA0, 0x80, 0x1F]),
              bytes([0x20]), bytes([0xA0]), SNAP[:20], SNAP[20:]]
    for part in sent_a:                         # CHECK's and TURN's checksums come apart
        a.sendall(part)
        time.sleep(0.05)
    for part in (bytes([0xC0]), bytes([0xE0, 0xF7])):
        b.sendall(part)
        time.sleep(0.05)
    b.sendall(SNAP[:11])
    time.sleep(0.1)
    b.close()                                   # gone, 31 cells short
    time.sleep(0.2)
    got_a = drain(a)
    a.close()
    # the other way round, so what the second console heard is seen too
    a, b = hello(b"ONE"), None
    time.sleep(0.2)
    b = hello(b"TWO")
    time.sleep(0.2)
    for part in sent_a:
        a.sendall(part)
        time.sleep(0.05)
    a.close()
    time.sleep(0.2)
    got_b = drain(b)
    b.close()
    time.sleep(0.2)
    p.terminate()
    log = [re.sub(r":\d+ connected", " connected", line.split(" ", 1)[1]) for line in p.communicate(timeout=10)[0].splitlines()]
    return refused, got_a, got_b, log


def main():
    res = [session([sys.executable, "-u", HERE + "/server/mg_relay_server.py", "--port", str(PORT)])]
    time.sleep(0.3)
    res.append(session([HERE + "/server/c/mg-relay", "--port", str(PORT)]))
    bad = 0
    start = bytes([12, 5])
    want_a = start + b"\0PLAYER\0\0\0\0" + bytes([0xC0, 0xE0, 0xF7]) + SNAP[:11] + bytes(31) + b"\xA0"
    want_b = start + b"\1ONE\0\0\0\0\0\0\0" + bytes([0x60, 0xFF, 0x17, 0x00, 0x5A, 0x1F, 0x80, 0x1F, 0x20, 0xA0]) + SNAP + b"\xA0"
    for who, (ref, ga, gb, log) in zip(("python", "c"), res):
        for what, got, want in (("refused", ref, b"<eof>"), ("host", ga, want_a), ("guest", gb, want_b)):
            if got != want:
                bad += 1
                print("%s %s:\n  got  %s\n  want %s" % (who, what, got.hex(" "), want.hex(" ")))
    if res[0][3] != res[1][3]:
        bad += 1
        print("DIFFERENT journals:")
        for x, y in zip(res[0][3], res[1][3]):
            if x != y:
                print("  python %s\n  c      %s" % (x, y))
    print("\n".join("  " + line for line in res[0][3] if "over" in line))
    print("server_diff: %s" % ("FAIL" if bad else "PASS"))
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
