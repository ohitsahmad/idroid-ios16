#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Record distinct panel-link frames and correlate them with CI's present snapshots."""
import csv
import hashlib
import re
import socket
import sys
import time
from pathlib import Path

from panel import read_message, write_png


def digest(pixels):
    return hashlib.sha256(pixels).hexdigest()


def watch(store, stop):
    store.mkdir(parents=True, exist_ok=True)
    while not stop.exists():
        try:
            client = socket.create_connection(('127.0.0.1', 27042), timeout=.15)
            break
        except OSError:
            time.sleep(.02)
    else:
        return
    client.settimeout(None)
    previous = None
    with client, (store / 'wire.csv').open('w', buffering=1) as out:
        csvout = csv.writer(out)
        csvout.writerow(('wire_sequence', 'received_monotonic_ms', 'pixel_sha256', 'image'))
        rows = 0
        try:
            while not stop.exists():
                kind, f = read_message(client)
                if kind != 'frame':
                    continue
                received = time.monotonic_ns() // 1_000_000
                w, h, seq, pixels = f
                sha = digest(pixels)
                if sha == previous:
                    continue
                previous = sha
                rows += 1
                image = f'wire-{rows:04d}-seq-{seq}.png' if rows <= 64 else ''
                if image:
                    write_png(store / image, w, h, pixels)
                csvout.writerow((seq, received, sha, image))
        except (OSError, EOFError):
            pass


def finish(store, raw):
    store.mkdir(parents=True, exist_ok=True)
    samples = []
    for path in sorted(raw.glob('*.bgra')):
        match = re.fullmatch(r'(\d+)-(\d+)-(\d+)-(\d+)-(\d+)-(\d+)x(\d+)\.bgra', path.name)
        if not match:
            continue
        pid, n, swap, surface, ms, w, h = map(int, match.groups())
        p = bytearray(path.read_bytes())
        if len(p) != w * h * 4:
            continue
        p[0::4], p[2::4] = p[2::4], p[0::4]
        p[3::4] = b'\xff' * (w * h)
        image = f'present-{pid}-{n:02d}-swap-{swap}-surface-{surface}.png'
        write_png(store / image, w, h, p)
        samples.append((pid, n, swap, surface, ms, digest(p), image))
    with (store / 'presents.csv').open('w') as out:
        w = csv.writer(out)
        w.writerow(('pid', 'present_index', 'swap_id', 'surface_id', 'guest_log_monotonic_ms', 'pixel_sha256', 'image'))
        w.writerows(samples)
    surfaces = []
    for path in sorted(raw.glob('surface-*.bgra')):
        match = re.fullmatch(r'surface-(\d+)-(\d+)x(\d+)-([0-9a-f]{16})\.bgra', path.name)
        if not match:
            continue
        sid, sw, sh = int(match.group(1)), int(match.group(2)), int(match.group(3))
        sha = match.group(4)
        p = bytearray(path.read_bytes())
        if len(p) != sw * sh * 4:
            continue
        p[0::4], p[2::4] = p[2::4], p[0::4]
        p[3::4] = b'\xff' * (sw * sh)
        image = f'surface-{sid}-{sw}x{sh}-{sha[:8]}.png'
        write_png(store / image, sw, sh, p)
        surfaces.append((sid, sw, sh, sha, image))
    with (store / 'surfaces.csv').open('w') as out:
        writer = csv.writer(out)
        writer.writerow(('surface_id', 'width', 'height', 'pixel_sha256', 'image'))
        writer.writerows(surfaces)
    wire = store / 'wire.csv'
    rows = list(csv.DictReader(wire.open())) if wire.exists() else []
    with (store / 'wire-correlated.csv').open('w') as out:
        w = csv.writer(out)
        w.writerow(('wire_sequence', 'received_monotonic_ms', 'pixel_sha256', 'image',
                    'closest_logged_swap', 'present_monotonic_ms', 'delta_ms', 'pixels_match'))
        for r in rows:
            t = int(r['received_monotonic_ms'])
            matching = [s for s in samples if s[5] == r['pixel_sha256'] and s[4] <= t]
            nearest = min(matching or samples, key=lambda a: abs(a[4] - t), default=None)
            fields = (nearest[2], nearest[4], t-nearest[4], nearest[5] == r['pixel_sha256']) if nearest else ('','','','')
            w.writerow((*r.values(), *fields))
    print(f'Panel history: {len(rows)} changed wire frames ({sum(bool(r["image"]) for r in rows)} PNGs, cap 64)')
    print(f'At present(): {len(samples)} surface snapshots, {len({s[5] for s in samples})} distinct pixel hashes (cap 16 per process)')
    print(f'Beyond the front buffer: {len(surfaces)} surface images saved ({len({s[0] for s in surfaces})} surfaces)')


if __name__ == '__main__':
    {'watch': watch, 'finish': finish}[sys.argv[1]](Path(sys.argv[2]), Path(sys.argv[3]))
