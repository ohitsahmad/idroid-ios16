#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Take bounded, evenly spaced CI panel samples without keeping every frame."""
import csv
import hashlib
import socket
import sys
import time
from pathlib import Path

from panel import Frames, write_png


def capture(path, duration, port=27042):
    path.mkdir(parents=True, exist_ok=True)
    start = time.monotonic()
    times = [duration * i / 5 for i in range(6)]
    rows, saved = [], []
    try:
        sock = socket.create_connection(('127.0.0.1', port), timeout=0.5)
    except OSError as exc:
        print(f'Panel capture unavailable: {exc}')
        time.sleep(max(0, start + duration - time.monotonic()))
    else:
        with sock:
            sock.settimeout(None)
            frames = Frames(sock)
            frames.start()
            for i, at in enumerate(times):
                time.sleep(max(0, start + at - time.monotonic()))
                with frames.cond:
                    frame, count, on = frames.last, frames.count, frames.on
                    if frame is None and i == 0:
                        frames.cond.wait_for(lambda: frames.last is not None, 0.75)
                        frame, count, on = frames.last, frames.count, frames.on
                elapsed = round(time.monotonic() - start, 3)
                if frame is None:
                    rows.append((elapsed, '', count, str(on), '', ''))
                    continue
                w, h, seq, pixels = frame
                digest = hashlib.sha256(pixels).hexdigest()
                name = f'frame-{i:02d}-seq-{seq}.png'
                write_png(path / name, w, h, pixels)
                rows.append((elapsed, seq, count, str(on), digest, name))
                saved.append(digest)
    with (path / 'samples.csv').open('w') as out:
        writer = csv.writer(out)
        writer.writerow(('seconds', 'sequence', 'frames_received', 'panel_on', 'pixel_sha256', 'image'))
        writer.writerows(rows)
    n = len(set(saved))
    print(f'Panel capture: {len(saved)} saved frames, {n} distinct images over {duration:g}s')
    if not saved:
        print('Visible UI: unverified (no panel frames)')
    elif n == 1:
        print('Visible UI: needs visual review (no image change observed)')
    else:
        print('Visible UI: needs visual review (panel image changed; inspect saved frames)')


if __name__ == '__main__':
    capture(Path(sys.argv[1]), float(sys.argv[2]))
