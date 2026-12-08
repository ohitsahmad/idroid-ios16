#!/usr/bin/env python3
"""Talks to ikernel's panel link (kernel/hostlink.h) from the development machine.

  adb forward tcp:27042 tcp:27042
  tools/panel.py shot out.png              # the current frame
  tools/panel.py tap 0.5 0.5               # coordinates are 0..1 across the panel
  tools/panel.py swipe 0.5 0.98 0.5 0.4 [seconds]
  tools/panel.py key power|volup|voldown   # press and release a button
  tools/panel.py wake                      # press the side button if the panel is off
  tools/panel.py watch DIR [seconds]       # saves every frame received meanwhile
  tools/panel.py rec swipe ... save DIR 5  # every 5th frame presented during the actions

Several commands can follow each other: `swipe ... shot after.png` (a shot after an
action waits a moment for the screen to settle).
"""
import socket
import struct
import sys
import threading
import time
import zlib

FRAME, POWER, TOUCH, KEY = 0x42464449, 0x57504449, 0x43544449, 0x594B4449


def recv_exact(s, n):
    buf = bytearray()
    while len(buf) < n:
        chunk = s.recv(min(1 << 20, n - len(buf)))
        if not chunk:
            raise EOFError("panel link closed")
        buf += chunk
    return bytes(buf)


def read_message(s):
    """('frame', (w, h, seq, rgba)) or ('power', on)."""
    magic, a, b, c = struct.unpack("<4I", recv_exact(s, 16))
    if magic == POWER:
        return "power", bool(a)
    assert magic == FRAME, hex(magic)
    return "frame", (a, b, c, recv_exact(s, a * b * 4))


class Frames(threading.Thread):
    """Reads every frame the link sends; keeps the newest."""

    def __init__(self, sock):
        super().__init__(daemon=True)
        self.sock, self.cond = sock, threading.Condition()
        self.last, self.count, self.at, self.keep, self.on = None, 0, 0.0, None, None

    def run(self):
        try:
            while True:
                kind, f = read_message(self.sock)
                with self.cond:
                    if kind == "power":
                        self.on = f
                    else:
                        self.last, self.count, self.at = f, self.count + 1, time.time()
                        if self.keep is not None:
                            self.keep.append(f)
                    self.cond.notify_all()
        except (EOFError, OSError):
            with self.cond:
                self.cond.notify_all()

    def settled(self, quiet):
        """The newest frame once none has arrived for `quiet` seconds, or after twice that
        if the screen keeps animating."""
        with self.cond:
            while self.last is None:
                self.cond.wait()
            end = time.time() + 2 * quiet
            while time.time() - self.at < quiet and time.time() < end:
                self.cond.wait(min(quiet - (time.time() - self.at), end - time.time()) + 0.01)
            return self.last


def write_png(path, w, h, rgba):
    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data))
    rows = b"".join(b"\0" + rgba[y * w * 4:(y + 1) * w * 4] for y in range(h))
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)) +
                chunk(b"IDAT", zlib.compress(rows, 3)) + chunk(b"IEND", b""))


def touch(s, phase, x, y, finger=0):
    s.sendall(struct.pack("<3I2f", TOUCH, finger, phase, x, y))


def main(argv):
    s = socket.create_connection(("127.0.0.1", 27042))
    s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
    frames = Frames(s)
    frames.start()
    acted = False
    i = 0
    while i < len(argv):
        cmd = argv[i]
        if cmd == "shot":
            w, h, seq, px = frames.settled(1.5 if acted else 0.3)
            write_png(argv[i + 1], w, h, px)
            print(f"{argv[i + 1]}: frame {seq}, {w}x{h} ({frames.count} received), panel {'on' if frames.on else 'off'}")
            i += 2
        elif cmd == "tap":
            x, y = float(argv[i + 1]), float(argv[i + 2])
            touch(s, 0, x, y)
            time.sleep(0.08)
            touch(s, 2, x, y)
            acted = True
            i += 3
        elif cmd == "swipe":
            x1, y1, x2, y2 = (float(v) for v in argv[i + 1:i + 5])
            i += 5
            dur = 0.3
            if i < len(argv) and argv[i].replace(".", "").isdigit():
                dur = float(argv[i])
                i += 1
            steps = max(2, int(dur / 0.016))
            touch(s, 0, x1, y1)
            for k in range(1, steps + 1):
                time.sleep(dur / steps)
                touch(s, 1, x1 + (x2 - x1) * k / steps, y1 + (y2 - y1) * k / steps)
            touch(s, 2, x2, y2)
            acted = True
        elif cmd == "wake":  # the side button, if the panel is off
            with frames.cond:
                while frames.on is None:
                    frames.cond.wait()
                on = frames.on
            if not on:
                for down in (1, 0):
                    s.sendall(struct.pack("<5I", KEY, 0x0C, 0x30, down, 0))
                    time.sleep(0.08)
                with frames.cond:
                    frames.cond.wait_for(lambda: frames.on, 5)
            acted = True
            i += 1
        elif cmd == "key":
            usage = {"power": 0x30, "volup": 0xE9, "voldown": 0xEA, "home": 0x40}[argv[i + 1]]
            s.sendall(struct.pack("<5I", KEY, 0x0C, usage, 1, 0))
            time.sleep(0.08)
            s.sendall(struct.pack("<5I", KEY, 0x0C, usage, 0, 0))
            acted = True
            i += 2
        elif cmd == "watch":
            out = argv[i + 1]
            i += 2
            dur = 10.0
            if i < len(argv) and argv[i].replace(".", "").isdigit():
                dur = float(argv[i])
                i += 1
            with frames.cond:
                frames.keep = []
            time.sleep(dur)
            with frames.cond:
                kept, frames.keep = frames.keep, None
            for w, h, seq, px in kept:
                write_png(f"{out}/frame-{seq:05d}.png", w, h, px)
            print(f"{out}: {len(kept)} frames")
        elif cmd == "rec":  # keep the frames from here on, for `save`
            with frames.cond:
                frames.keep = []
            i += 1
        elif cmd == "save":  # save DIR [every]: every Nth frame kept since `rec`
            out = argv[i + 1]
            i += 2
            every = 1
            if i < len(argv) and argv[i].isdigit():
                every = int(argv[i])
                i += 1
            with frames.cond:
                kept, frames.keep = frames.keep or [], None
            for w, h, seq, px in kept[::every]:
                write_png(f"{out}/frame-{seq:05d}.png", w, h, px)
            print(f"{out}: {len(kept)} frames, {len(kept[::every])} saved")
        elif cmd == "sleep":
            time.sleep(float(argv[i + 1]))
            i += 2
        else:
            sys.exit(__doc__)
    time.sleep(0.05)


if __name__ == "__main__":
    main(sys.argv[1:])
