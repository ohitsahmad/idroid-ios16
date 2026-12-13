#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""A header declares a function; the definition sits inside the .cpp's anonymous namespace.

That parses, gets internal linkage, and fails at link with "undefined symbol" - which is exactly
what cost a boot on 6bb9fba. The syntax check cannot see it, so it is checked here instead: for
every function declared in kernel/*.h, find its definitions at column 0 and reject them when every
one of them lives inside an anonymous namespace.
"""
import re, sys, pathlib

root = pathlib.Path(__file__).resolve().parents[2] / "kernel"
decl = re.compile(r'^[A-Za-z_][A-Za-z0-9_:<>, *&]*\b([A-Za-z_][A-Za-z0-9_]*)\s*\(')
skip_words = {"if", "for", "while", "switch", "return", "sizeof", "static_assert", "decltype"}

names = set()
for h in sorted(root.glob("*.h")):
    for line in h.read_text().splitlines():
        if not line.rstrip().endswith(";") or line.startswith((" ", "\t", "//", "#")):
            continue
        if "static" in line.split("(")[0]:
            continue
        m = decl.match(line)
        if m and m.group(1) not in skip_words:
            names.add(m.group(1))

def anon_ranges(text):
    """Line ranges of anonymous namespaces, by brace depth: a function body inside one also closes
    with a bare "}" at column 0, so matching closing braces would end the range at the first
    function that ends."""
    ranges, start, depth = [], None, 0
    for i, line in enumerate(text.splitlines(), 1):
        code = re.sub(r'"([^"\\]|\\.)*"', '""', line)
        code = code.split("//")[0]
        if start is None and re.fullmatch(r"\s*namespace\s*\{", code):
            start, depth = i, 0
        if start is not None:
            depth += code.count("{") - code.count("}")
            if depth == 0 and i > start:
                ranges.append((start, i))
                start = None
    return ranges

defs_public, defs_private = {}, {}
for cpp in sorted(root.glob("*.cpp")):
    text = cpp.read_text()
    ranges = anon_ranges(text)
    for i, line in enumerate(text.splitlines(), 1):
        if line.startswith((" ", "\t", "//", "#")):
            continue
        m = decl.match(line)
        if not m:
            continue
        name = m.group(1)
        inside = any(a < i < b for a, b in ranges)
        (defs_private if inside else defs_public).setdefault(name, []).append(f"{cpp.name}:{i}")

bad = []
for name in sorted(names):
    if name in defs_public:
        continue
    if name in defs_private:
        bad.append(f"{defs_private[name][0]}: {name}() is declared in a header and defined only "
                   f"inside an anonymous namespace, so it has no external linkage")

if bad:
    print("FAIL exported symbols:")
    print("\n".join(bad[:10]))
    sys.exit(1)
print(f"export check: {len(names)} header declarations all reachable")
