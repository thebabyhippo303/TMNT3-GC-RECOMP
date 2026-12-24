#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""kept_registers.py CORE...: a core for PCs must not lose the registers of the game.

The runtime's rarely used helpers promise to keep every register of the code that calls them. clang (seen with 20 and 21) saves and restores
the 256-bit registers in such a function and then puts a vzeroupper in front of its return, which clears the upper half of all of them: the
game goes on with zeros. It takes a rare rounding case at the wrong moment, so a replay can pass and a player still meets it. The Lifter's
runtime keeps the compiler from doing that since December 22, 2026. This reads the machine code itself, so it needs no symbols and also
finds the fault in a core that was built somewhere else.
"""
import mmap
import re
import sys

# a 256-bit register loaded from the stack: vmovups, vmovaps, vmovdqu or vmovdqa ymm, [rsp + n]
_LOAD = (rb"\xc5[\x7c-\x7f\xfc-\xff][\x10\x28\x6f](?:[\x04\x0c\x14\x1c\x24\x2c\x34\x3c]\x24|[\x44\x4c\x54\x5c\x64\x6c\x74\x7c]\x24.|"
         rb"[\x84\x8c\x94\x9c\xa4\xac\xb4\xbc]\x24.{4})")
_FREE = rb"(?:\x48\x83\xc4.|\x48\x81\xc4.{4})?(?:\x41?[\x58-\x5f])*"        # add rsp, n and pops
_WIPE = re.compile(rb"\xc5\xf8\x77" + _FREE + rb"[\xc3\xe9\xeb]", re.S)     # vzeroupper, then it returns or jumps on
_KEPT = re.compile(_LOAD + _FREE + rb"\Z", re.S)


def lost(core) -> int:
    """How many functions in this core restore registers and then clear half of them. 0 is right, for any system."""
    with open(core, "rb") as f, mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as m:
        return sum(1 for w in _WIPE.finditer(m) if _KEPT.search(m[max(0, w.start() - 48):w.start()]))


def problem(core) -> str:
    """Why this core can't be used, or ''."""
    n = lost(core)
    return f"{n} helper function{'s' if n > 1 else ''} in it lose{'' if n > 1 else 's'} registers of the game. Check for updates, then build it again" if n else ""


if __name__ == "__main__":
    bad = 0
    for p in sys.argv[1:]:
        n = lost(p)
        bad += n > 0
        print(f"{n:6d}  {'FAULTY' if n else 'clean '}  {p}")
    sys.exit(1 if bad else 0)
