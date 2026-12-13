#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# A syntax check that runs on the machine that writes the code.
#
# The kernel is aarch64-only: signals.h and trap.h read mcontext_t fields that exist only in the
# aarch64 ucontext and pin its offsets with static_asserts, so on an x86_64 developer box the real
# headers stop the compiler before it reaches a line of our own code. Every mistake of the kind we
# kept making - a member access on the wrong type, a name that is out of scope - therefore reached
# CI, and each one cost a whole boot cycle to find.
#
# This stubs the ucontext layout only (same offsets, so the static_asserts still hold) and leaves
# every other header real. It does not produce aarch64 code and does not link: it rejects the class
# of error that a boot would otherwise be spent discovering.
#
# Usage: scripts/syntax-check.sh [file.cpp ...]   (default: the sources this port changes)
set -euo pipefail
cd "$(dirname "$0")/.."
CXX=${CXX:-g++}
STUB=scripts/ci/aarch64-ucontext.h
files=("$@")
if [[ ${#files[@]} -eq 0 ]]; then
  # signals.cpp, loader.cpp and path.cpp need aarch64-only symbols (HWCAP_PACA, and headers this
  # box does not carry), so they are not in the default set; pass them explicitly to try.
  files=(kernel/ipc.cpp kernel/mig.cpp kernel/mach.cpp kernel/bsd.cpp kernel/proc.cpp
         kernel/threads.cpp kernel/shm.cpp kernel/iokit.cpp kernel/main.cpp)
fi
fail=0
for f in "${files[@]}"; do
  if ! "$CXX" -fsyntax-only -std=gnu++20 -Wall -Wextra -Wno-unused-parameter \
       -include "$STUB" -Ikernel "$f" 2>/tmp/syntax-check.err; then
    echo "FAIL $f"
    grep -E 'error:' /tmp/syntax-check.err | head -10
    fail=1
  fi
done
[[ $fail -ne 0 ]] && exit $fail

# Parsing is not enough. A function declared in a header and defined inside the .cpp's anonymous
# namespace parses cleanly, gets internal linkage and fails at link with "undefined symbol", which
# is exactly what cost a boot on 6bb9fba. Objects cannot be built here for that check (several
# sources carry inline aarch64 assembly), so the question is answered on the text: every function a
# header declares must have a definition outside an anonymous namespace somewhere in kernel/.
python3 scripts/ci/check-exports.py || exit 1
echo "syntax check: ${#files[@]} sources parse"
