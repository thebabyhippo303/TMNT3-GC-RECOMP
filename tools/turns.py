# SPDX-License-Identifier: GPL-3.0-only
"""How builds share one machine. Every compiler takes one of the machine's places, and the steps that need a lot of memory go one after
the other, so three cores can be built at once. The locks are the system's own: they end with the program that holds them."""
import fcntl
import os
import random
import time
from contextlib import contextmanager
from pathlib import Path


def places() -> int:
    """How many compilers may run here at once: one per processor thread, as long as each has about 1 GB of memory."""
    gb = os.sysconf("SC_PAGE_SIZE") * os.sysconf("SC_PHYS_PAGES") / (1 << 30)
    return max(1, min(os.cpu_count() or 4, int(gb)))


@contextmanager
def place(folder: Path, count: int):
    order = random.sample(range(count), count)
    while True:
        for n in order:
            f = (folder / f"place-{n}").open("w")
            try:
                fcntl.flock(f, fcntl.LOCK_EX | fcntl.LOCK_NB)
            except BlockingIOError:
                f.close()
                continue
            try:
                yield
            finally:
                f.close()
            return
        time.sleep(0.1)


@contextmanager
def alone(folder: Path, what: str):
    """The memory of this machine for one big step. Shell steps take the same lock with flock."""
    with (folder / "memory").open("w") as f:
        try:
            fcntl.flock(f, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            print(f"@RC_WAIT|{what}: waiting until another build is through its own big step on this machine", flush=True)
            fcntl.flock(f, fcntl.LOCK_EX)
        yield
