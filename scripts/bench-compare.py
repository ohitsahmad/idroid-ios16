#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later

"""Compares two builds of ikernel by the guest's timings of its basic operations
(tests/guest/bench.c), on this machine (arm64 Linux, as IDROID_TARGET=local).

  scripts/bench-compare.py [--rounds N] [--limit PERCENT] [--summary FILE] ROOT BASE HEAD

ROOT is a root with /usr/local/bin/bench in it (scripts/run.sh puts it there), BASE and HEAD
the two ikernels. The two are run in turn, N times each (BASE HEAD HEAD BASE ..., so neither
always follows the other), since a machine shared with others is not as fast one minute as
the next: a stored number from another day says little, the other build a second later a
lot. An operation counts as slower when HEAD's median and HEAD's fastest run are both more
than PERCENT above BASE's: the median alone moves with the machine's load, the fastest run
alone with one lucky run. Exit status 1 when one is; the table goes to standard output and,
as Markdown, to FILE (a workflow's $GITHUB_STEP_SUMMARY).
"""
import argparse
import os
import re
import statistics
import subprocess
import sys
import tempfile

LINE = re.compile(r"^(\S.*?)\s+([0-9]+(?:\.[0-9]+)?) ms$")


def run(ikernel, root, scratch):
    out = subprocess.run(
        [ikernel, "--root", root, "--scratch", scratch, "--panel-port", "0", "/usr/local/bin/bench"],
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace", timeout=300).stdout
    lines = out.splitlines()
    if "done" not in lines:
        sys.exit(f"bench-compare.py: {ikernel} did not finish the run:\n{out[-2000:]}")
    return {m.group(1): float(m.group(2)) for m in map(LINE.match, lines) if m}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--rounds", type=int, default=10)
    ap.add_argument("--limit", type=float, default=15.0)
    ap.add_argument("--summary")
    ap.add_argument("root")
    ap.add_argument("base")
    ap.add_argument("head")
    a = ap.parse_args()
    root = os.path.realpath(a.root)
    builds = {"base": os.path.realpath(a.base), "head": os.path.realpath(a.head)}
    times = {"base": {}, "head": {}}
    with tempfile.TemporaryDirectory(prefix="idroid-bench-") as scratch:
        run(builds["base"], root, scratch)  # the files read once, for both
        for i in range(a.rounds):
            for which in (("base", "head") if i % 2 == 0 else ("head", "base")):
                for name, ms in run(builds[which], root, scratch).items():
                    times[which].setdefault(name, []).append(ms)

    rows, slower = [], []
    for name, base in times["base"].items():
        head = times["head"].get(name)
        if not head:
            continue
        bm, hm, bl, hl = statistics.median(base), statistics.median(head), min(base), min(head)
        dm = (hm / bm - 1) * 100 if bm else 0.0
        dl = (hl / bl - 1) * 100 if bl else 0.0
        bad = dm > a.limit and dl > a.limit
        if bad:
            slower.append(name)
        rows.append((name, bm, hm, dm, bl, hl, dl, "slower" if bad else ""))

    head = ("operation", "base median", "head median", "change", "base fastest", "head fastest", "change", "")
    cells = [head] + [(n, f"{bm:.2f} ms", f"{hm:.2f} ms", f"{dm:+.1f}%", f"{bl:.2f} ms", f"{hl:.2f} ms", f"{dl:+.1f}%", v)
                      for n, bm, hm, dm, bl, hl, dl, v in rows]
    widths = [max(len(r[i]) for r in cells) for i in range(len(head))]
    for r in cells:
        print("  ".join(c.ljust(w) for c, w in zip(r, widths)).rstrip())
    verdict = (f"slower by more than {a.limit:g}%: {', '.join(slower)}" if slower
               else f"nothing slower by more than {a.limit:g}%")
    print(f"{a.rounds} runs of each; {verdict}")
    if a.summary:
        with open(a.summary, "a") as f:
            f.write("### ikernel: basic operations, base against head\n\n")
            f.write("| " + " | ".join(head) + " |\n|" + " --- |" * len(head) + "\n")
            for r in cells[1:]:
                f.write("| " + " | ".join(r) + " |\n")
            f.write(f"\n{a.rounds} runs of each, in turn. {verdict[0].upper() + verdict[1:]}.\n")
    return 1 if slower else 0


if __name__ == "__main__":
    sys.exit(main())
