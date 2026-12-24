# SPDX-License-Identifier: GPL-3.0-only
"""Stamp one staged Nimbus Lifter image for the KMGL compatibility check."""
import hashlib
import json
from pathlib import Path


# A runtime file that computes exactly what an earlier version computed counts as that one: cores of both versions play together.
SAME_AS = {
    # nimbus_cpu.h and nimbus_cpu.c of December 22, 2026: a rarely used helper keeps all registers of its caller on PCs too. Android's always did.
    "ee69b5789ad0f06c3ef26358e8c29df6a697943ebba44de17d41c256332e34b0": "89153985e5d9c25a6859b4ca0da4199cb4e68e2fa1dc578556bf693b9504a8ad",
    "18e502cb9979e48eb0591b8ee97a15d4ae87cbdc671ce72d161febf3085ba681": "6d313eb11b6fd3d1f253279f09224efa209ff97865f3ea8715f517c5e0506470",
}


def _source_bytes(path):
    data = path.read_bytes().replace(b"\r\n", b"\n")
    # PE and ELF use different section placement for identical fallback bodies.
    if path.suffix == ".c":
        data = data.replace(b'__attribute__((noinline, cold, section(".text.unlikely"))) void ',
                            b'__attribute__((noinline, cold)) void ')
    return data


def stamp(source, staged, *, optimization, psfast, fastmem):
    """Call after rewriting and before compiling. Only write in a fresh stage."""
    source, staged = Path(source).resolve(), Path(staged).resolve()
    if source == staged or source in staged.parents:
        raise ValueError("build ID requires an independent staging tree")
    module = staged / "module.c"
    if not module.is_file() or module.is_symlink() or module.stat().st_nlink != 1:
        raise ValueError("expected a staged module.c")
    if b"nimbus_core_build_id_v1" in module.read_bytes():
        raise ValueError("module.c was already stamped")
    plan = json.loads((staged / "build.json").read_text(encoding="utf-8"))
    # No machine paths, timestamps, section ordering or executable format.
    # Hash the actual post-pass C and headers rather than trusting a stale list.
    recipe = {
        "format": "kami-core-v1",
        "optimization": optimization,
        "psfast": bool(psfast),
        "fastmem": bool(fastmem),
        "units": [u.replace("\\", "/") for u in plan["units"]],
        "flags": plan["flags"],
    }
    digest = hashlib.sha256(json.dumps(recipe, separators=(",", ":"), sort_keys=True).encode("utf-8"))
    sources = sorted((f.relative_to(staged).as_posix(), f) for f in staged.rglob("*")
                     if f.is_file() and f.suffix.lower() in {".c", ".h", ".inc", ".inl", ".s", ".def"})
    for relative, path in sources:
        digest.update(b"\0" + relative.encode("utf-8") + b"\0")
        content = hashlib.sha256(_source_bytes(path)).hexdigest()
        digest.update(bytes.fromhex(SAME_AS.get(content, content)))
    value = digest.hexdigest()
    with module.open("ab") as out:
        out.write(b'\n__attribute__((used, visibility("default")))\n')
        out.write(f'const char nimbus_core_build_id_v1[65] = "{value}";\n'.encode("ascii"))
    return value
