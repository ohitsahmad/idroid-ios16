#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Take bounded, evenly spaced CI panel samples without keeping every frame."""
import csv
import hashlib
import math
import socket
import sys
import time
from pathlib import Path

from panel import Frames, write_png


def capture(path, duration, port=27042, interval=None):
    path.mkdir(parents=True, exist_ok=True)
    start = time.monotonic()
    step = interval if interval is not None else duration / 5
    if duration <= 0 or step <= 0:
        raise ValueError('duration and interval must be positive')
    times = [step * i for i in range(math.ceil(duration / step))
             if step * i < duration and not math.isclose(step * i, duration)] + [duration]
    frames_received = 0
    full_stream = False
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
            with frames.cond:
                frames_received = frames.count
                full_stream = frames.is_alive()
    with (path / 'samples.csv').open('w') as out:
        writer = csv.writer(out)
        writer.writerow(('seconds', 'sequence', 'frames_received', 'panel_on', 'pixel_sha256', 'image'))
        writer.writerows(rows)
    n = len(set(saved))
    print(f'Panel capture: {len(saved)} saved samples, {n} distinct sampled images; frames_received={frames_received}; requested window={duration:g}s')
    print('Panel received more than one frame: ' + ('yes' if frames_received > 1 else 'no' if full_stream and frames_received else 'unverified'))
    if not full_stream:
        print('Panel stream unavailable or closed before the end of the window')
    if not saved:
        print('Visible UI: unverified (no panel frames)')
    elif n == 1:
        print('Visible UI: needs visual review (no image change observed)')
    else:
        print('Visible UI: needs visual review (panel image changed; inspect saved frames)')


if __name__ == '__main__':
    capture(Path(sys.argv[1]), float(sys.argv[2]), interval=float(sys.argv[3]) if len(sys.argv) > 3 else None)
