# SPDX-License-Identifier: GPL-3.0-only
"""One file with a whole program in it, for Linux and Windows: the launcher, and behind it everything it needs.

The layout is that of the Nimbus 2.4 one-file builds (package/pack.py, read by nimbushost_bundle.c):
  [the launcher] [entries ...] [index: one record for each entry] [trailer]
Entries: "app" (all files, a NIMTAR1 archive in zstd), "program" (what the program is called, as JSON) and "files" (size and name of each file).
"""
from __future__ import annotations

import hashlib
import json
import shutil
import struct
import subprocess
import tempfile
from pathlib import Path

ENTRY = struct.Struct("<24sIIQQQQ")         # name, flags (1: zstd), 0, offset, size, unpacked size, key
TRAILER = struct.Struct("<8sQQQ")
MAGIC = b"SAGASPK1"


def _zstd(src: Path, dst: Path, unpack: bool = False) -> None:
    exe = shutil.which("zstd")
    if exe:
        subprocess.run([exe, "-q", "-f", *(["-d"] if unpack else ["-T0", "-12"]), str(src), "-o", str(dst)], check=True)
        return
    try:
        from compression import zstd         # Python 3.14
    except ImportError:
        raise FileNotFoundError("the program zstd is missing. Install it to pack the finished programs") from None
    with (zstd.open(src, "rb") if unpack else src.open("rb")) as i, (dst.open("wb") if unpack else zstd.open(dst, "wb", level=12)) as o:
        shutil.copyfileobj(i, o, 4 << 20)


def no_console(exe: Path) -> None:
    """A Windows program that opens windows of its own: without this Windows puts a black console beside them. What it prints still
    goes where the launcher sends it."""
    data = bytearray(exe.read_bytes())
    at = struct.unpack_from("<I", data, 0x3C)[0] + 24 + 68           # Subsystem in the optional header: 3 is a console program, 2 has windows
    if data[:2] != b"MZ" or struct.unpack_from("<H", data, at)[0] not in (2, 3):
        raise ValueError(f"{exe.name} isn't a Windows program")
    struct.pack_into("<H", data, at, 2)
    exe.write_bytes(data)


def write(launcher: Path, app: Path, program: dict, out: Path) -> None:
    """Put the folder `app` behind the launcher. program: title, slug, id and version."""
    files = sorted((p for p in app.rglob("*") if p.is_file()), key=lambda p: p.relative_to(app).as_posix())
    with tempfile.TemporaryDirectory(dir=out.parent, prefix=".pack-") as tmp:
        tar, packed = Path(tmp, "app.nimtar"), Path(tmp, "app.zst")
        with tar.open("wb") as o:
            o.write(b"NIMTAR1\0")
            for p in files:
                name = p.relative_to(app).as_posix().encode()
                o.write(struct.pack("<H", len(name)) + name + struct.pack("<Q", p.stat().st_size))
                with p.open("rb") as i:
                    shutil.copyfileobj(i, o, 4 << 20)
            o.write(struct.pack("<H", 0))
        _zstd(tar, packed)
        with packed.open("rb") as f:
            key = int.from_bytes(hashlib.file_digest(f, "sha256").digest()[:8], "little")
        listing = "".join(f"{p.stat().st_size} {p.relative_to(app).as_posix()}\n" for p in files).encode()
        what = json.dumps({**{k: program[k] for k in ("title", "slug", "id", "version")}, "key": f"{key:016x}"}).encode()
        index = []
        part = out.with_name(out.name + ".part")
        with part.open("wb") as o:
            with launcher.open("rb") as i:
                shutil.copyfileobj(i, o, 4 << 20)
            for name, data in (("program", what), ("files", listing)):
                index.append(ENTRY.pack(name.encode(), 0, 0, o.tell(), len(data), len(data), int.from_bytes(hashlib.sha256(data).digest()[:8], "little")))
                o.write(data)
            index.append(ENTRY.pack(b"app", 1, 0, o.tell(), packed.stat().st_size, tar.stat().st_size, key))
            with packed.open("rb") as i:
                shutil.copyfileobj(i, o, 4 << 20)
            at = o.tell()
            o.write(b"".join(index) + TRAILER.pack(MAGIC, at, len(index), 0))
        part.chmod(0o755)
        part.replace(out)


def read(path: Path, into: Path) -> tuple[dict, Path]:
    """Take such a file apart: (what the program is called, its folder below `into`). The launcher is put beside it as `launcher`.
    Raises ValueError when anything in it isn't as it was packed."""
    size = path.stat().st_size
    with path.open("rb") as f:
        f.seek(size - TRAILER.size)
        magic, at, count, _ = TRAILER.unpack(f.read(TRAILER.size))
        if magic != MAGIC or not 0 < count < 256 or at + count * ENTRY.size + TRAILER.size != size:
            raise ValueError("it has no program in it, or it is cut off")
        f.seek(at)
        entries = {e[0].rstrip(b"\0").decode(): e for e in (ENTRY.unpack(f.read(ENTRY.size)) for _ in range(count))}
        raw = {}
        for name in ("program", "files"):
            f.seek(entries[name][3])
            raw[name] = f.read(entries[name][4])
            if int.from_bytes(hashlib.sha256(raw[name]).digest()[:8], "little") != entries[name][6]:
                raise ValueError(f"its part {name!r} is damaged")
        into.mkdir(parents=True, exist_ok=True)
        f.seek(0)
        with (into / "launcher").open("wb") as o:
            o.write(f.read(min(e[3] for e in entries.values())))
        packed, tar = into / "app.zst", into / "app.nimtar"
        f.seek(entries["app"][3])
        h, left = hashlib.sha256(), entries["app"][4]
        with packed.open("wb") as o:
            while left and (b := f.read(min(left, 4 << 20))):
                h.update(b); o.write(b); left -= len(b)
    if int.from_bytes(h.digest()[:8], "little") != entries["app"][6] or json.loads(raw["program"])["key"] != f"{entries['app'][6]:016x}":
        raise ValueError("the program in it is damaged")
    _zstd(packed, tar, unpack=True)
    packed.unlink()
    app, listed = into / "app", []
    with tar.open("rb") as f:
        if f.read(8) != b"NIMTAR1\0":
            raise ValueError("the program in it is damaged")
        while n := struct.unpack("<H", f.read(2))[0]:
            name = f.read(n).decode()
            left, = struct.unpack("<Q", f.read(8))
            if name.startswith("/") or ".." in name.split("/"):
                raise ValueError(f"a file in it has a bad name: {name}")
            listed.append(f"{left} {name}\n")
            to = app / name
            to.parent.mkdir(parents=True, exist_ok=True)
            with to.open("wb") as o:
                while left:
                    b = f.read(min(left, 4 << 20))
                    if not b:
                        raise ValueError("the program in it is cut off")
                    o.write(b); left -= len(b)
    tar.unlink()
    if "".join(listed).encode() != raw["files"]:
        raise ValueError("its list of files is wrong")
    return json.loads(raw["program"]), app
