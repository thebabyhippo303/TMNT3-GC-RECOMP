# SPDX-License-Identifier: GPL-3.0-only
"""Open a finished package the way a player's device will, and check that the program inside can reach its core.

Building without an error does not show that a package works. This opens the finished file for the exact core that was
meant to go in and for what the program needs to load it. A Linux package is started, unpacks itself, and each part of
it is started. A Windows or Android package can't run here, so its own checksums and file formats are checked instead.
It does not replace playing it on a real device.
"""
from __future__ import annotations

import hashlib
import json
import os
import platform as host
import re
import struct
import subprocess
import sys
import tempfile
import zipfile
from collections.abc import Iterable
from pathlib import Path

try:
    from . import onefile as OF
except ImportError:             # started on its own
    import onefile as OF

_EXTRACT_NATIVE_LIBS = 0x010104EA       # android:extractNativeLibs
_ARM64, _X86_64 = 183, 62                # e_machine in an ELF file


def _hash(stream) -> str:
    h = hashlib.sha256()
    while chunk := stream.read(1 << 20):
        h.update(chunk)
    return h.hexdigest()


def apk_seal_problem(raw: bytes) -> str:
    """Why Android would refuse to install this .apk, or ''. The signing block (v2 or v3) holds a checksum of the whole
    file, so any change after signing shows. Who signed it is not checked here: apksigner does that when it signs."""
    end = raw.rfind(b"PK\5\6")
    if end < 0:
        return "it isn't a complete .apk"
    central, = struct.unpack_from("<I", raw, end + 16)
    if raw[central - 16:central] != b"APK Sig Block 42":
        return "it isn't signed, so Android won't install it"
    size, = struct.unpack_from("<Q", raw, central - 24)
    start, pos, blocks = central - size - 8, central - size, {}
    while pos < central - 24:
        n, kind = struct.unpack_from("<QI", raw, pos)
        blocks[kind] = raw[pos + 12:pos + 8 + n]
        pos += 8 + n
    part = lambda b: b[4:4 + struct.unpack_from("<I", b)[0]]            # the first length-prefixed piece of b
    wanted: dict[str, bytes] = {}
    for kind in (0xF05368C0, 0x7109871A):                               # v3, v2
        if kind in blocks:
            digests = part(part(part(part(blocks[kind]))))              # signers > signer > signed data > digests
            while digests:
                one, digests = part(digests), digests[4 + struct.unpack_from("<I", digests)[0]:]
                name = {0x0101: "sha256", 0x0103: "sha256", 0x0201: "sha256", 0x0301: "sha256",
                        0x0102: "sha512", 0x0104: "sha512", 0x0202: "sha512"}.get(struct.unpack_from("<I", one)[0])
                if name:
                    wanted[name] = part(one[4:])
            break
    if not wanted:
        return "its signature holds no checksum that can be checked"
    tail = raw[end:end + 16] + struct.pack("<I", start) + raw[end + 20:]
    for name, digest in wanted.items():
        parts = [hashlib.new(name, b"\xa5" + struct.pack("<I", len(c)) + c).digest()
                 for area in (raw[:start], raw[central:end], tail) for at in range(0, len(area), 1 << 20) for c in (area[at:at + (1 << 20)],)]
        if hashlib.new(name, b"\x5a" + struct.pack("<I", len(parts)) + b"".join(parts)).digest() != digest:
            return "it was changed or damaged after it was signed, so Android won't install it"
    return ""


def manifest_flag(axml: bytes, resource: int) -> bool | None:
    """A true/false attribute of a compiled AndroidManifest.xml, by its resource number; None when it is not set."""
    if len(axml) < 8 or struct.unpack_from("<H", axml)[0] != 0x0003:
        raise ValueError("AndroidManifest.xml isn't in Android's compiled form")
    pos, ids = 8, []
    while pos + 8 <= len(axml):
        kind, head, size = struct.unpack_from("<HHI", axml, pos)
        if size < 8 or pos + size > len(axml):
            break
        if kind == 0x0180:                                  # resource numbers of the attribute names, in order
            ids = list(struct.unpack_from(f"<{(size - head) // 4}I", axml, pos + head))
        elif kind == 0x0102:                                # start of an element
            ext = pos + head
            start, step, count = struct.unpack_from("<HHH", axml, ext + 8)
            for i in range(count):
                _, name, _, _, _, typ, val = struct.unpack_from("<IIIHBBI", axml, ext + start + i * step)
                if name < len(ids) and ids[name] == resource and typ == 0x12:
                    return val != 0
        pos += size
    return None


_ANDROID_NEEDS = ("AndroidManifest.xml", "classes.dex", "resources.arsc", "assets/game.json", "lib/arm64-v8a/libmain.so", "lib/arm64-v8a/libSDL3.so",
                  "lib/arm64-v8a/libtnrp_import.so", "lib/arm64-v8a/libsagas_live_graphics.so")
_WINDOWS_NEEDS = ("bin/kami-gc.exe", "launcher/game.json", "eop/bin/libsagas_live_graphics.dll",
                  "eop/bin/webgpu_dawn.dll", "eop/bin/dxcompiler.dll", "eop/bin/dxil.dll")
_LINUX_NEEDS = ("bin/kami-gc", "launcher/game.json", "eop/lib/libsagas_live_graphics.so")
# Libraries the system itself provides. Anything else a file loads has to be in the package.
# Microsoft's Visual C++ runtime isn't part of Windows and isn't in the package: the player's PC must already have it.
_WINDOWS_RUNTIME = re.compile(r"(?i)^(?:msvcp140(?:_\w+)?|vcruntime140(?:_1)?|concrt140)\.dll$")
_ANDROID_SYSTEM = frozenset("libc.so libm.so libdl.so liblog.so libandroid.so libEGL.so libGLESv1_CM.so libGLESv2.so libGLESv3.so "
                            "libvulkan.so libOpenSLES.so libaaudio.so libjnigraphics.so libmediandk.so libcamera2ndk.so libz.so "
                            "libnativewindow.so libsync.so".split())
_WINDOWS_SYSTEM = re.compile(
    r"(?i)^(?:api-ms-win-.*|ext-ms-.*|kernel32|kernelbase|user32|gdi32|shell32|ole32|oleaut32|advapi32|ws2_32|winmm|imm32|version|"
    r"setupapi|cfgmgr32|dwmapi|d3d1[12]|d3d12core|d3dcompiler_47|dxgi|opengl32|vulkan-1|comdlg32|comctl32|shlwapi|shcore|iphlpapi|bcrypt|"
    r"bcryptprimitives|crypt32|ntdll|ucrtbase|msvcrt|hid|uxtheme|avrt|propsys|userenv|rpcrt4|secur32|psapi|dbghelp|powrprof|mfplat|"
    r"mfreadwrite|mf|xinput.*|dinput8|gdiplus|wtsapi32|synchronization)\.(?:dll|drv)$")


# What a Linux desktop provides. A build PC may have more installed than a player does, so anything else must be packed.
_LINUX_SYSTEM = re.compile(
    r"^(?:ld-linux-x86-64|lib(?:c|m|dl|pthread|rt|stdc\+\+|gcc_s|atomic|z|png16|freetype|fontconfig|expat|X11|X11-xcb|Xext|Xcursor|Xi|"
    r"Xrandr|Xfixes|Xss|xcb|xkbcommon|wayland-client|wayland-cursor|wayland-egl|decor-0|drm|gbm|EGL|GL|vulkan|asound|pulse|"
    r"pipewire-0\.3|dbus-1|udev))\.so(?:\.\d+)*$")


def elf_needs(raw: bytes, machine: int) -> list[str]:
    """The libraries a 64-bit Linux or Android file loads at start."""
    if raw[:6] != b"\x7fELF\x02\x01" or struct.unpack_from("<H", raw, 18)[0] != machine:
        raise ValueError("a program file in it is damaged or made for another kind of processor")
    phoff, = struct.unpack_from("<Q", raw, 0x20)
    size, count = struct.unpack_from("<HH", raw, 0x36)
    heads = [struct.unpack_from("<IIQQQQQQ", raw, phoff + i * size) for i in range(count)]
    place = lambda addr: next(h[2] + addr - h[3] for h in heads if h[0] == 1 and h[3] <= addr < h[3] + h[5])
    tags = [struct.unpack_from("<QQ", raw, off) for h in heads if h[0] == 2 for off in range(h[2], h[2] + h[5], 16)]
    table = next((v for t, v in tags if t == 5), None)
    if table is None:
        return []
    base = place(table)
    return [raw[base + v: raw.index(b"\0", base + v)].decode() for t, v in tags if t == 1]


def elf_newest(raw: bytes) -> dict[str, tuple[int, ...]]:
    """The newest version of each system library a Linux file asks for, for example {"GLIBC": (2, 38)}. An older one can't start it."""
    phoff, = struct.unpack_from("<Q", raw, 0x20)
    size, count = struct.unpack_from("<HH", raw, 0x36)
    heads = [struct.unpack_from("<IIQQQQQQ", raw, phoff + i * size) for i in range(count)]
    place = lambda addr: next(h[2] + addr - h[3] for h in heads if h[0] == 1 and h[3] <= addr < h[3] + h[5])
    tags = {t: v for h in heads if h[0] == 2 for t, v in (struct.unpack_from("<QQ", raw, off) for off in range(h[2], h[2] + h[5], 16))}
    out: dict[str, tuple[int, ...]] = {}
    if 5 not in tags or 0x6FFFFFFE not in tags:       # no names, or nothing with a version
        return out
    names, at = place(tags[5]), place(tags[0x6FFFFFFE])
    for _ in range(tags[0x6FFFFFFF]):
        entries, first, following = struct.unpack_from("<2xH4xII", raw, at)
        one = at + first
        for _ in range(entries):
            name, step = struct.unpack_from("<8xII", raw, one)
            what, _, number = raw[names + name: raw.index(b"\0", names + name)].decode().partition("_")
            if re.fullmatch(r"\d+(?:\.\d+)*", number):
                out[what] = max(out.get(what, ()), tuple(map(int, number.split("."))))
            one += step
        at += following
    return out


def pe_needs(raw: bytes) -> list[str]:
    """The libraries a 64-bit Windows file loads at start."""
    pe, = struct.unpack_from("<I", raw, 0x3C)
    count, opt = struct.unpack_from("<H12xH", raw, pe + 6)
    head = pe + 24
    if raw[:2] != b"MZ" or raw[pe:pe + 6] != b"PE\0\0\x64\x86" or struct.unpack_from("<H", raw, head)[0] != 0x20B:
        raise ValueError("a program file in it is damaged or not for 64-bit Windows")
    imports, = struct.unpack_from("<I", raw, head + 112 + 8)
    secs = [struct.unpack_from("<IIII", raw, head + opt + i * 40 + 8) for i in range(count)]
    place = lambda rva: next(o + rva - v for n, v, r, o in secs if v <= rva < v + max(n, r))
    out, at = [], place(imports) if imports else 0
    while at and any(entry := struct.unpack_from("<5I", raw, at)):
        name = place(entry[3])
        out.append(raw[name: raw.index(b"\0", name)].decode())
        at += 20
    return out


def _gaps(names: Iterable[str], needs: Iterable[str], libraries: dict[str, list[str]], system, shared: str) -> list[str]:
    """Everything the program needs that isn't where it will be looked for: beside the file that needs it, or in `shared`.
    libraries: each program file in the package -> the libraries it loads. system(name): the player's device has it."""
    have = {n.lower() for n in names}
    missing = [n for n in needs if n.lower() not in have]
    for name, libs in libraries.items():
        folder = name.rpartition("/")[0]
        missing += [f"{lib} (needed by {name.rsplit('/', 1)[-1]})" for lib in libs
                    if not system(lib) and not {f"{d}/{lib}".lower() for d in (folder, shared)} & have]
    return sorted(set(missing))


def _incomplete(missing: list[str]) -> str:
    return f"it's missing {', '.join(missing[:6])}{' and more' if len(missing) > 6 else ''}" if missing else ""


def _told(info) -> list[dict]:
    """What game.json says about each game. A program with several has a list of them."""
    return list(info.get("games") or [info]) if isinstance(info, dict) else []


def _game_file(info, cores: dict[str, str]) -> str:
    """game.json has to describe exactly these games with exactly these cores."""
    told = {str(g.get("id", "")).upper(): str(g.get("core_sha256", "")).lower() for g in _told(info)}
    if set(told) != set(cores):
        return "its game.json is for other games"
    return "" if told == cores else "its game.json describes another core"


def _core_and_extras(info: dict, cores: dict[str, str], names, open_file) -> str:
    """The desktop launcher's game.json: each core must be the chosen one and every other file it names must be there."""
    for g in _told(info):
        core = str(g.get("core", "")).replace("\\", "/")
        if core not in names:
            return "the launcher points at a core that isn't in the package"
        if hashlib.sha256(open_file(core)).hexdigest() != cores.get(str(g.get("id", "")).upper()):
            return "the core in the package isn't the one that was chosen"
        lost = [str(g[k]) for k in ("core_base", "rel_images", "shader_seed") if g.get(k) and str(g[k]) not in names]
        if lost:
            return _incomplete(lost)
    return _game_file(info, cores)


def _telltale(files: Iterable[tuple[str, bytes]], private: Iterable[str]) -> str:
    """What is published must not carry private words. File paths from a build can hold the name of the person who built it."""
    words = [w.lower().encode() for w in private]
    me = Path.home().name.lower()
    if me not in ("user", "root", "runner", "home", "ubuntu"):
        words += [f"/home/{me}/".encode(), f"/users/{me}/".encode(), f"\\users\\{me}\\".encode()]
    for name, data in files:
        low = data.lower()
        if any(w in low for w in words):
            return f"{name} carries a private name or path from the PC it was built on"
    return ""


def _android(path: Path, cores: dict[str, str], private: Iterable[str]) -> str:
    with zipfile.ZipFile(path) as z:
        names, libs = z.namelist(), "lib/arm64-v8a"
        for game_id, core_sha in cores.items():
            core = f"{libs}/lib{game_id}.so"
            if core not in names:
                return "the core isn't in the package"
            with z.open(core) as f:
                if _hash(f) != core_sha:
                    return "the core in the package isn't the one that was chosen"
        loads = {n: elf_needs(z.read(n), _ARM64) for n in names if n.startswith(libs + "/") and n.endswith(".so")}
        why = _incomplete(_gaps(names, _ANDROID_NEEDS, loads, _ANDROID_SYSTEM.__contains__, libs))
        if why:
            return why
        if manifest_flag(z.read("AndroidManifest.xml"), _EXTRACT_NATIVE_LIBS) is not True:
            return "Android won't unpack the core, so the app can't find it (android:extractNativeLibs isn't true)"
        dex, table = z.read("classes.dex"), z.read("resources.arsc")
        if dex[:4] != b"dex\n" or struct.unpack_from("<I", dex, 32)[0] != len(dex):
            return "the app's own code (classes.dex) is damaged"
        if struct.unpack_from("<H2xI", table) != (2, len(table)) or any(g.encode() not in table for g in cores):
            return "the app's settings (resources.arsc) are damaged or for another game"
        why = _game_file(json.loads(z.read("assets/game.json")), cores) or _telltale(((n, z.read(n)) for n in names), private)
    return why or apk_seal_problem(path.read_bytes())


def _windows(path: Path, cores: dict[str, str], private: Iterable[str]) -> str:
    with tempfile.TemporaryDirectory(dir=path.parent, prefix=".check-") as tmp:
        try:
            _, app = OF.read(path, Path(tmp))
        except ValueError as e:
            return str(e)
        launcher = Path(tmp, "launcher").read_bytes()
        files = {f.relative_to(app).as_posix(): f for f in app.rglob("*") if f.is_file()}
        read = lambda n: files[n].read_bytes()
        loads = {n: pe_needs(read(n)) for n in files if n.lower().endswith((".dll", ".exe"))}
        consoles = [n for n, raw in (("the launcher", launcher), ("bin/kami-gc.exe", read("bin/kami-gc.exe") if "bin/kami-gc.exe" in files else b"")) if raw
                    and struct.unpack_from("<H", raw, struct.unpack_from("<I", raw, 0x3C)[0] + 92)[0] != 2]
        if consoles:
            return f"{' and '.join(consoles)} would open a console window"
        why = _incomplete(_gaps(files, _WINDOWS_NEEDS, {**loads, "the launcher": pe_needs(launcher)},
                                lambda n: _WINDOWS_SYSTEM.match(n) or _WINDOWS_RUNTIME.match(n), "eop/bin"))
        return (why or _core_and_extras(json.loads(read("launcher/game.json")), cores, files, read)
                or _telltale([("the launcher", launcher), *((n, read(n)) for n in files)], private))


# Loads one library the way Kami does. For the core, also asks it which game it is.
_LOAD = """import ctypes, os, sys
lib = ctypes.CDLL(sys.argv[1], mode=os.RTLD_NOW)
if len(sys.argv) > 2:
    ask = getattr(lib, "nimbus_get_module", None) or lib.staticrecomp_get_module
    ask.restype = ctypes.c_void_p
    game = ctypes.string_at(ask() + 12, 8).split(bytes(1))[0].decode().upper()
    sys.exit(0 if game == sys.argv[2] else f"the core is for {game}")
"""


def _too_new(files: Iterable[tuple[str, bytes]], oldest: dict[str, tuple[int, ...]]) -> str:
    """Which program file would not start on the oldest system the program is made for."""
    for name, raw in files:
        for what, version in elf_newest(raw).items():
            if version > oldest.get(what, version):
                dots = lambda v: ".".join(map(str, v))
                return f"{name.rsplit('/', 1)[-1]} needs {what} {dots(version)}, and the oldest system it is made for has {dots(oldest[what])}"
    return ""


def _linux(path: Path, cores: dict[str, str], private: Iterable[str], oldest: dict[str, tuple[int, ...]]) -> str:
    if (host.system(), host.machine()) != ("Linux", "x86_64"):
        return "a Linux package has to be started to be checked, and this isn't a 64-bit Linux PC"
    with tempfile.TemporaryDirectory(dir=path.parent, prefix=".check-") as tmp:
        # No display is passed on, so nothing can open a window, and nothing touches the player's own folders.
        env = {"PATH": os.environ.get("PATH", os.defpath), "HOME": tmp, "TNRP_CACHE_DIR": f"{tmp}/cache", "TNRP_WORK": f"{tmp}/work"}

        def start(*cmd) -> tuple[int, str]:
            p = subprocess.run([str(c) for c in cmd], env=env, cwd=tmp, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                               stderr=subprocess.STDOUT, timeout=120)
            return p.returncode, p.stdout.decode("utf-8", "replace").strip()

        last = lambda text: text.splitlines()[-1][:200] if text else "it said nothing"
        # The launcher answers for every game. Some cores print lines of their own around that.
        ready = lambda text: {g for g in cores for ln in text.splitlines() if ln.startswith("OK:") and f"({g})" in ln} == set(cores)
        rc, said = start(path.resolve(), "--check")
        if rc or not ready(said):
            return f"it doesn't start: {last(said)}"
        app = Path(last(start(path.resolve(), "--print-dir")[1]))
        try:
            _, packed = OF.read(path, Path(tmp, "taken-apart"))         # what it unpacked is what was packed
        except ValueError as e:
            return str(e)
        files = {f.relative_to(app).as_posix(): f for f in app.rglob("*") if f.is_file() and f.name != ".complete"}
        read = lambda n: files[n].read_bytes()
        if {n: _hash(f.open("rb")) for n, f in files.items()} != {f.relative_to(packed).as_posix(): _hash(f.open("rb")) for f in packed.rglob("*") if f.is_file()}:
            return "it doesn't unpack to what was packed"
        launcher = Path(tmp, "taken-apart/launcher").read_bytes()
        loads = {n: elf_needs(read(n), _X86_64) for n in files if n == "bin/kami-gc" or re.search(r"\.so(?:\.\d+)*$", n)}
        loads["the launcher"] = elf_needs(launcher, _X86_64)
        why = (_incomplete(_gaps(files, _LINUX_NEEDS, loads, _LINUX_SYSTEM.match, "eop/lib"))
               or _too_new([("the launcher", launcher), *((n, read(n)) for n in loads if n in files)], oldest))
        info = {} if why else json.loads(read("launcher/game.json"))
        why = why or _core_and_extras(info, cores, files, read) or _telltale([("the launcher", launcher), *((n, read(n)) for n in files)], private)
        if why:
            return why
        env |= {"TNRP_APP_DIR": str(app), "LD_LIBRARY_PATH": str(app / "eop/lib")}      # as the launcher sets them for the game
        rc, said = start(app / "bin/kami-gc")               # with nothing to play, Kami says what it needs and stops
        if "kami-gc: --core is required" not in said:
            return f"Kami doesn't start: {last(said)}"
        for what, args in (("Eye of Providence", ["eop/lib/libsagas_live_graphics.so"]), *((f"the core of {g['id']}", [g[k], g["id"]]) for g in _told(info) for k in ("core", "core_base") if g.get(k))):
            rc, said = start(sys.executable, "-I", "-c", _LOAD, app / args[0], *args[1:])
            if rc:
                return f"{what} doesn't load: {last(said)}"
    return ""


def package_problem(path: Path, platform: str, cores: dict[str, str], private: Iterable[str] = (), oldest: dict[str, tuple[int, ...]] | None = None) -> str:
    """Why the program in this package could not start its games, or ''. cores: the code of each game and the SHA-256 of its core.
    private: words that must not be anywhere in it. oldest: the system libraries of the oldest Linux it has to start on, as in
    elf_newest(). Without it only this PC counts."""
    check = {"android": _android, "windows": _windows, "linux": lambda *a: _linux(*a, oldest or {})}.get(platform)
    if check is None:
        return f"there is no check for {platform}"
    try:
        return check(Path(path), {g.upper(): sha.lower() for g, sha in cores.items()}, tuple(private))
    except Exception as e:      # whatever goes wrong here, a package that wasn't checked to the end is refused
        return f"it can't be checked: {e or type(e).__name__}"


def remove_if_broken(path: Path, platform: str, cores: dict[str, str], private: Iterable[str] = (), oldest: dict[str, tuple[int, ...]] | None = None) -> str:
    """package_problem(), and a package that could not start its games is deleted together with its checksum line."""
    path = Path(path)
    why = package_problem(path, platform, cores, private, oldest)
    if why:
        path.unlink(missing_ok=True)
        sums = path.with_name("SHA256SUMS")
        if sums.is_file():
            keep = [ln for ln in sums.read_text(encoding="utf-8").splitlines() if ln.split(maxsplit=1)[-1].lstrip("*") != path.name]
            sums.write_text("".join(ln + "\n" for ln in keep), encoding="utf-8")
    return why


if __name__ == "__main__":
    args = [a for a in sys.argv[1:] if a != "--remove"]
    why = (remove_if_broken if "--remove" in sys.argv else package_problem)(Path(args[0]), args[1], dict(zip(args[2::2], args[3::2])))
    print(why or "OK")
    sys.exit(bool(why))
