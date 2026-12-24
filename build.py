#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Build this port from source on Linux (or WSL), using your own disc.

    python3 build.py package --disc GAME.iso                        Linux .run
    python3 build.py package --disc GAME.iso --platform windows     Windows .exe
    python3 build.py package --disc GAME.iso --platform android     Android .apk
    python3 build.py check                                          license, secret and game-data check

A port with several games needs the disc of each: --disc ONE.iso --disc TWO.iso

Each step can also be run alone: fetch, host, launcher, module. The newest host, renderer and lifter are used unless
you add --as-released, which repeats the versions in versions.json. Everything fetched or built goes to work/ and
dist/. Both are ignored by git, because work/ holds code generated from your disc. See docs/BUILDING.md.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import secrets
import shutil
import subprocess
import sys
import tarfile
import tempfile
import time
import urllib.error
import urllib.request
import xml.etree.ElementTree as ET
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent
WORK = ROOT / "work"
DIST = ROOT / "dist"
STACK = WORK / "stack"
PLATFORMS = ("linux", "windows", "android")
GC_MAGIC = b"\xc2\x33\x9f\x3d"
PORT = json.loads((ROOT / "game.json").read_text(encoding="utf-8"))
GAMES = PORT["games"]
FIRST = GAMES[0]["id"]
VERSIONS = json.loads((ROOT / "versions.json").read_text(encoding="utf-8"))


class BuildError(Exception):
    pass


def say(text: str) -> None:
    print(f"== {text}", flush=True)


def run(cmd: list, **kw) -> None:
    r = subprocess.run([str(c) for c in cmd], **kw)
    if r.returncode != 0:
        raise BuildError(f"{Path(str(cmd[0])).name} stopped with exit code {r.returncode}")


def need(*tools: str) -> None:
    missing = [t for t in tools if not shutil.which(t)]
    if missing:
        raise BuildError(f"these tools are missing: {', '.join(missing)}. docs/BUILDING.md lists what to install.")


def sha256(path: Path) -> str:
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def tree_sha256(root: Path) -> str:
    """One digest for the names and bytes of a source tree."""
    h = hashlib.sha256()
    for p in sorted(root.rglob("*"), key=lambda q: q.relative_to(root).as_posix()):
        if p.is_file():
            h.update(p.relative_to(root).as_posix().encode() + b"\0" + hashlib.sha256(p.read_bytes()).digest())
    return h.hexdigest()


# ---------------------------------------------------------------------------------------------- fetching the stack
def _open(url: str, timeout: float = 60):
    return urllib.request.urlopen(urllib.request.Request(url, headers={"User-Agent": "port-build"}), timeout=timeout)


def api(path: str):
    with _open(f"https://api.github.com/repos/{path}", 20) as r:
        return json.load(r)


def download(url: str, dst: Path, want: str = "") -> Path:
    if dst.is_file() and (not want or sha256(dst) == want):
        return dst
    dst.parent.mkdir(parents=True, exist_ok=True)
    say(f"Downloading {dst.name}")
    part = dst.with_name(dst.name + ".part")
    with _open(url) as r, part.open("wb") as f:
        shutil.copyfileobj(r, f, 1 << 20)
    if want and sha256(part) != want:
        part.unlink()
        raise BuildError(f"{dst.name} doesn't match its published checksum")
    os.replace(part, dst)
    return dst


def unpack(archive: Path, folder: Path) -> Path:
    """Unpack to folder, without the archive's single top folder."""
    if folder.is_dir():
        return folder
    folder.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=folder.parent) as tmp:
        out = Path(tmp) / "out"
        out.mkdir()
        if archive.suffix == ".zip":
            with zipfile.ZipFile(archive) as z:
                z.extractall(out)
        else:
            with tarfile.open(archive) as t:
                t.extractall(out, filter="data")
        kids = list(out.iterdir())
        (kids[0] if len(kids) == 1 and kids[0].is_dir() else out).rename(folder)
    return folder


def newest_commit(repo: str) -> tuple[str, str]:
    """(commit, name) of the newest release, else the newest tag, else the newest commit."""
    rel = [r for r in api(f"{repo}/releases?per_page=10") if not r.get("draft")]
    if rel:
        tag = max(rel, key=lambda r: r.get("published_at") or "")["tag_name"]
        return api(f"{repo}/commits/{tag}")["sha"], tag
    tags = api(f"{repo}/tags?per_page=1")
    if tags:
        return tags[0]["commit"]["sha"], tags[0]["name"]
    commit = api(f"{repo}/commits/HEAD")["sha"]
    return commit, f"main @ {commit[:7]}"


def fetch_source(key: str, released: bool) -> tuple[Path, Path, str, str]:
    """(folder, archive, commit, version) for the host or the lifter."""
    pin = VERSIONS[key]
    if released:
        commit, version = pin["commit"], pin["version"]
    elif key == "host":
        commit = api(f"{pin['repo']}/commits/HEAD")["sha"]
        version = f"main @ {commit[:7]}"
    else:
        commit, version = newest_commit(pin["repo"])
    arc = download(f"https://codeload.github.com/{pin['repo']}/tar.gz/{commit}", STACK / f"{key}-{commit[:12]}.tar.gz")
    fresh = not (STACK / f"{key}-{commit[:12]}").is_dir()
    folder = unpack(arc, STACK / f"{key}-{commit[:12]}")
    if fresh and commit == pin["commit"] and tree_sha256(folder) != pin["tree_sha256"]:
        shutil.rmtree(folder)
        raise BuildError(f"the downloaded {key} source doesn't match versions.json")
    say(f"{key}: {version}")
    return folder, arc, commit, version


def fetch_renderer(platform: str, released: bool) -> tuple[Path, Path, str]:
    """(folder, archive, version) of the renderer release for one platform."""
    pin = VERSIONS["renderer"]
    if released:
        asset = pin["assets"].get(platform)
        if not asset:
            raise BuildError(f"versions.json has no renderer for {platform}; build without --as-released")
        tag, name, want = pin["version"], asset["name"], asset["sha256"]
    else:
        rx = re.compile(pin["asset_patterns"][platform], re.I)
        found = []
        for rel in api(f"{pin['repo']}/releases?per_page=15"):
            names = [a["name"] for a in rel.get("assets", [])]
            hit = next((n for n in names if rx.search(n)), "")
            if hit and "SHA256SUMS" in names and not rel.get("draft"):
                found.append((rel.get("published_at") or "", rel["tag_name"], hit))
        if not found:
            raise BuildError(f"no renderer release with checksums was found for {platform}")
        _, tag, name = max(found)
        with _open(f"https://github.com/{pin['repo']}/releases/download/{tag}/SHA256SUMS") as r:
            sums = {ln.split(None, 1)[1].strip().lstrip("*"): ln.split()[0].lower()
                    for ln in r.read().decode().splitlines() if len(ln.split()) >= 2}
        want = sums.get(name, "")
        if not want:
            raise BuildError(f"the renderer release lists no checksum for {name}")
    arc = download(f"https://github.com/{pin['repo']}/releases/download/{tag}/{name}", STACK / name, want)
    say(f"renderer: {tag} ({platform})")
    return unpack(arc, STACK / f"renderer-{platform}-{tag}"), arc, tag


# ---------------------------------------------------------------------------------------------- host and launcher
def tool(name: str, cfg: dict | Path, mark: str) -> None:
    """Run one of the tools/ workers and make sure it reported success. cfg: its settings, or the file they are in."""
    p = subprocess.Popen([sys.executable, "-u", str(ROOT / "tools" / name), json.dumps(cfg) if isinstance(cfg, dict) else str(cfg)],
                         stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace")
    ok = False
    assert p.stdout is not None
    for line in p.stdout:
        line = line.rstrip()
        if line.startswith(mark):
            ok = True
        elif line.startswith("@"):
            print(f"   {line.split('|')[-1]}", flush=True)
        elif line:
            print(f"   {line}", flush=True)
    if p.wait() != 0 or not ok:
        raise BuildError(f"tools/{name} failed; its last lines are above")


def build_host(platform: str, released: bool) -> tuple[Path, Path, str]:
    """(kami-gc, host source folder, version)"""
    need("cmake")
    folder, arc, commit, version = fetch_source("host", released)
    name = "kami-gc.exe" if platform == "windows" else "kami-gc"
    out = WORK / "host" / platform / commit[:12] / name
    if not out.is_file():
        say(f"Building the host for {platform}")
        with tempfile.TemporaryDirectory(dir=WORK) as tmp:
            tool("host_build.py", {"platform": platform, "source_tgz": str(arc), "work_dir": tmp, "output_bin": str(out)}, "@RC_KDONE|")
    return out, folder, version


def find_mingw() -> Path:
    roots = [Path(os.environ["LLVM_MINGW"])] if os.environ.get("LLVM_MINGW") else []
    roots += sorted((Path.home() / "toolchains").glob("llvm-mingw-*"), reverse=True)
    roots += sorted(Path("/opt").glob("llvm-mingw*"), reverse=True)
    for r in roots:
        if (r / "bin/x86_64-w64-mingw32-clang++").is_file():
            return r / "bin"
    raise BuildError("llvm-mingw wasn't found. Set LLVM_MINGW to its folder.")


def resources(folder: Path) -> Path:
    """The name, version and icon Windows shows for the .exe."""
    safe = lambda t: t.encode("ascii", "replace").decode().replace('"', "'").replace("\\", " ")
    numbers = ([int(n) for n in re.findall(r"[0-9]+", PORT["version"])] + [0, 0, 0, 0])[:4]
    folder.mkdir(parents=True, exist_ok=True)
    shutil.copy2(ROOT / "launcher/icon.ico", folder / "app.ico")
    (folder / "app.rc").write_text(fill((ROOT / "packaging/windows.rc").read_text(encoding="utf-8"), NUMBERS=",".join(map(str, numbers)),
                                        TITLE=safe(PORT["title"]), VERSION=safe(PORT["version"])), encoding="utf-8")
    return folder


def build_launcher(platform: str) -> Path:
    need("cmake", "ninja")
    pin = VERSIONS["sdl3"]
    src = unpack(download(pin["url"], STACK / f"SDL3-{pin['version']}.tar.gz", pin["sha256"]), STACK / f"SDL3-{pin['version']}")
    win = platform == "windows"
    exe = ".exe" if win else ""
    out = WORK / "launcher" / platform / f"tnrp-launcher{exe}"
    sdl = WORK / "launcher" / f"sdl-{platform}"
    stamp = out.with_name("source.sha256")
    want = tree_sha256(ROOT / "launcher") + pin["sha256"] + PORT["version"]
    if out.is_file() and stamp.is_file() and stamp.read_text() == want:
        return out
    mingw = find_mingw() if win else None
    if not (sdl / "lib/libSDL3.a").is_file():
        say(f"Building SDL {pin['version']} for {platform}")
        flags = ["-DCMAKE_BUILD_TYPE=Release", "-DSDL_SHARED=OFF", "-DSDL_STATIC=ON", "-DSDL_TEST_LIBRARY=OFF",
                 "-DSDL_TESTS=OFF", f"-DCMAKE_INSTALL_PREFIX={sdl}", "-DCMAKE_INSTALL_LIBDIR=lib"]
        if win:
            flags += ["-DCMAKE_SYSTEM_NAME=Windows", f"-DCMAKE_C_COMPILER={mingw}/x86_64-w64-mingw32-clang",
                      f"-DCMAKE_CXX_COMPILER={mingw}/x86_64-w64-mingw32-clang++", f"-DCMAKE_RC_COMPILER={mingw}/x86_64-w64-mingw32-windres",
                      "-DSDL_AUDIO=OFF", "-DSDL_CAMERA=OFF", "-DSDL_SENSOR=OFF", "-DSDL_POWER=OFF", "-DSDL_VULKAN=OFF",
                      "-DSDL_OPENGL=OFF", "-DSDL_OPENGLES=OFF", "-DSDL_RENDER_D3D12=OFF", "-DSDL_RENDER_GPU=OFF", "-DSDL_HAPTIC=OFF"]
        with tempfile.TemporaryDirectory(dir=WORK) as tmp:
            run(["cmake", "-S", src, "-B", tmp, "-G", "Ninja", *flags], stdout=subprocess.DEVNULL)
            run(["cmake", "--build", tmp], stdout=subprocess.DEVNULL)
            run(["cmake", "--install", tmp], stdout=subprocess.DEVNULL)
    say(f"Building the launcher for {platform}")
    out.parent.mkdir(parents=True, exist_ok=True)
    env = {**os.environ, "KEEP": str(out.with_name("parts"))}
    if win:
        env |= {"LLVM_MINGW": str(mingw.parent), "RES": str(resources(out.with_name("res")))}
    run(["bash", ROOT / "launcher/compile.sh", platform, sdl, out], env=env)
    stamp.write_text(want)
    return out


# ---------------------------------------------------------------------------------------------- the lifted modules
def _build_disc_importer() -> Path:
    """Compile a small CLI over the bundled 2.4 importer (launcher/import/) to open RVZ/WIA/CISO/GCZ/ZIP/7z/RAR discs."""
    imp_root = ROOT / "launcher/import"
    out = WORK / "import/tnrp-disc-open"
    stamp = out.with_name("import.sha256")
    want = tree_sha256(imp_root)
    if out.is_file() and stamp.is_file() and stamp.read_text() == want:
        return out
    cc = shutil.which("cc") or shutil.which("clang") or shutil.which("gcc")
    cxx = shutil.which("c++") or shutil.which("clang++") or shutil.which("g++")
    ar = shutil.which("ar") or shutil.which("llvm-ar")
    if not (cc and cxx and ar):
        raise BuildError("a C/C++ compiler is needed to unpack compressed discs or archives")
    out.parent.mkdir(parents=True, exist_ok=True)
    inc = out.parent / "shim"
    (inc / "SDL3").mkdir(parents=True, exist_ok=True)
    (inc / "SDL3/SDL_atomic.h").write_text(
        "#pragma once\ntypedef struct { volatile int value; } SDL_AtomicInt;\n"
        "static inline int SDL_GetAtomicInt(SDL_AtomicInt* a) { return __atomic_load_n(&a->value, __ATOMIC_RELAXED); }\n"
        "static inline int SDL_SetAtomicInt(SDL_AtomicInt* a, int v) { return __atomic_exchange_n(&a->value, v, __ATOMIC_RELAXED); }\n",
        encoding="utf-8",
    )
    lib = out.parent / "libtnrp_import.a"
    say("Building the disc importer")
    run(["bash", imp_root / "build_import.sh", "linux", lib],
        env={**os.environ, "CC": cc, "CXX": cxx, "AR": ar, "SDL_INCLUDE": str(inc)}, stdout=subprocess.DEVNULL)
    main_c = out.parent / "disc_open.c"
    main_c.write_text(
        '#include <stdio.h>\n#include <stdlib.h>\n#include "tnrp_import.h"\n'
        'int main(int argc, char** argv) {\n'
        '  if (argc < 4 || (argc - 3) % 2) return 2;\n'
        '  int n = (argc - 3) / 2;\n'
        '  TnrpGame* g = calloc((size_t)n, sizeof(TnrpGame));\n'
        '  for (int i = 0; i < n; i++) { g[i].id = argv[3 + 2 * i]; g[i].dol_sha256 = argv[4 + 2 * i]; }\n'
        '  TnrpProgress p = {0}; char err[512] = "";\n'
        '  int hit = tnrp_import_disc(argv[1], g, n, 0, argv[2], &p, err, sizeof err);\n'
        '  free(g);\n'
        '  if (hit < 0) { fprintf(stderr, "%s\\n", err[0] ? err : "could not open disc"); return 1; }\n'
        '  printf("%d\\n", hit); return 0;\n'
        '}\n',
        encoding="utf-8",
    )
    run([cxx, "-O2", "-I", inc, "-I", imp_root / "src/launcher", main_c, lib, "-lpthread", "-o", out], stdout=subprocess.DEVNULL)
    stamp.write_text(want)
    return out


def open_disc(given: Path) -> tuple[dict, Path]:
    """(the game it is, its image). Any Nimbus 2.4 format: ISO, GCM, NKit, RVZ, WIA, CISO, GCZ, ZIP, 7z or RAR (including parts)."""
    if not given.is_file():
        raise BuildError(f"there's no file at {given}")
    with given.open("rb") as f:
        head = f.read(0x20)
    if head[0x1C:0x20] != GC_MAGIC:
        key = hashlib.sha256(f"{given.resolve()}|{given.stat().st_size}|{given.stat().st_mtime_ns}".encode()).hexdigest()[:12]
        out = WORK / "disc" / key
        found = next((p for g in GAMES if (p := out / f"{g['id']}.iso").is_file()), None)
        if found is None:
            out.mkdir(parents=True, exist_ok=True)
            tool_bin = _build_disc_importer()
            say(f"Unpacking {given.name}")
            args = [str(tool_bin), str(given), str(out)]
            for g in GAMES:
                args += [g["id"], g.get("main_dol_sha256") or ""]
            r = subprocess.run(args, capture_output=True, text=True)
            if r.returncode != 0:
                raise BuildError((r.stderr or r.stdout or f"{given.name} could not be unpacked").strip())
            idx = int(r.stdout.strip().splitlines()[-1])
            found = out / f"{GAMES[idx]['id']}.iso"
        given = found
        with given.open("rb") as f:
            head = f.read(0x20)
    if head[0x1C:0x20] != GC_MAGIC:
        raise BuildError(f"{given.name} isn't a GameCube disc image.")
    got = head[:6].decode("ascii", "replace")
    game = next((g for g in GAMES if g["id"] == got), None)
    if game is None:
        raise BuildError(f"this disc is {got}; this port is for {', '.join(g['id'] for g in GAMES)}")
    return game, given


def recipe(game: dict, disc_reader, folder: Path) -> Path:
    """The lift profile, with any files it takes from the disc put beside it."""
    shutil.copytree(ROOT / game["lift"]["folder"], folder, dirs_exist_ok=True)
    for rel in game["lift"].get("disc_files", []):
        entry = disc_reader.by_path.get(rel.lower())
        if entry is None:
            raise BuildError(f"the disc has no file named {rel}")
        dst = folder / "disc" / Path(rel).name
        dst.parent.mkdir(exist_ok=True)
        dst.write_bytes(disc_reader.read(entry))
    return folder / "profile.json"


def lift(game: dict, disc: Path, released: bool, jobs: int) -> Path:
    """Translate the game's code to C. Returns the lifter's output folder."""
    lifter, _, commit, version = fetch_source("lifter", released)
    exe = lifter / "nimbus-lift"
    exe.chmod(0o755)
    out = WORK / "lift" / game["id"]
    stamp = out.with_name(f"{game['id']}.json")
    key = {"lifter": commit, "recipe": tree_sha256(ROOT / game["lift"]["folder"]), "options": game["lift"]["options"]}
    if stamp.is_file() and json.loads(stamp.read_text()) == key and (out / "source/build.json").is_file():
        return out
    sys.path.insert(0, str(lifter / "tools/nimbus-lifter-gc"))
    from gxtex.disc import Disc                       # the lifter's own disc reader, which also reads NKit images
    with Disc(disc, load_fst=bool(game["lift"].get("disc_files"))) as d:
        dol = hashlib.sha256(d.main_dol()).hexdigest()
        if game["main_dol_sha256"] and dol != game["main_dol_sha256"]:
            raise BuildError(f"the disc of {game['title']} has the right game ID, but its main.dol is a different version from the one this port was made with")
        shutil.rmtree(out, ignore_errors=True)
        stamp.unlink(missing_ok=True)
        out.parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=WORK) as tmp:
            profile = recipe(game, d, Path(tmp) / "recipe")
            say(f"Lifting {game['title']} with Nimbus Lifter {version}. This takes several minutes.")
            run([exe, "--target", "gc", "--input", disc, "--out", out, "--profile", profile, "--jobs", jobs, *game["lift"]["options"]])
    if json.loads((out / "result.json").read_text()).get("status") != "emitted" or not (out / "source/build.json").is_file():
        raise BuildError("the lifter finished without the game's C code")
    opt_apply = ROOT / game["lift"]["folder"] / "optimizations" / "apply.py"
    if opt_apply.is_file():
        say(f"Applying post-lift kernel optimizations for {game['title']}…")
        run([sys.executable, opt_apply, out / "source"])
    stamp.write_text(json.dumps(key))
    return out


def build_module(platform: str, game: dict, disc: Path, released: bool, jobs: int) -> Path:
    out = lift(game, disc, released, jobs)
    made_with = hashlib.sha256(b"".join(p.read_bytes() for p in (out.with_name(f"{game['id']}.json"), ROOT / "tools/compile_core.py",
                                                                 ROOT / "tools/module_flags.json")))
    name = {"linux": f"{game['id']}.so", "windows": f"{game['id']}.dll", "android": f"lib{game['id']}.so"}[platform]
    lib = WORK / "module" / platform / made_with.hexdigest()[:12] / name
    if not lib.is_file():
        say(f"Compiling the lifted code of {game['title']} for {platform}")
        spec = json.loads((ROOT / "tools/module_flags.json").read_text())
        images = json.loads((out / "result.json").read_text()).get("images") or []       # the game's extra pieces of code
        with tempfile.TemporaryDirectory(dir=WORK) as tmp:
            code, settings = Path(tmp) / "code.tar.gz", Path(tmp) / "settings.json"
            with tarfile.open(code, "w:gz", compresslevel=1) as t:
                for folder in ("source", *(m["source"] for m in images)):
                    t.add(out / folder, folder)
            settings.write_text(json.dumps({
                "system": platform, "mode": "plain", "recipe": spec["recipes"][platform], "source": str(code),
                "modules": [{"prefix": m["prefix"], "source": m["source"]} for m in images], "work": str(Path(tmp) / "core"),
                "output": str(lib), "turns": str(WORK / "turns"), "jobs": jobs, "abi_data": spec["abi_data"], "abi_func": spec["abi_func"]}))
            tool("compile_core.py", settings, "@RC_XDONE|")
    return lib


def extra_code(game: dict) -> list[str]:
    """Where the host finds each of the game's extra pieces of code. The lift names them; an older lifter leaves that to the recipe."""
    images = json.loads((WORK / "lift" / game["id"] / "result.json").read_text()).get("images") or []
    listed = ROOT / game["lift"]["folder"] / "rel-images.txt"
    lines = [str(m["place"]) for m in images if m.get("place")] or (listed.read_text(encoding="utf-8").splitlines() if listed.is_file() else [])
    return [ln.strip() for ln in lines if ln.strip() and not ln.startswith("#")]


# ---------------------------------------------------------------------------------------------- packages
def game_json(places: dict[str, str], modules: dict[str, Path], host: str, renderer: str) -> str:
    """What the launchers read. places: where each game's module is in the package. "games" has to come last."""
    games = [{"schema": 1, "console": g["console"], "id": g["id"], "title": g["title"], "slug": PORT["slug"],
              "version": PORT["version"], "core": places[g["id"]], "core_sha256": sha256(modules[g["id"]]),
              "main_dol_sha256": g["main_dol_sha256"], "target_fps": g["target_fps"], "idle": g["idle"],
              "rel_images": f"cores/{g['id']}/rel-images.txt" if extra_code(g) else "",
              "shader_seed": "", "kami": host, "eop": renderer, "banner": "", "icon": "icon.png"} for g in GAMES]
    d = games[0] if len(games) == 1 else {**games[0], "title": PORT["title"], "games": games}
    return json.dumps(d, indent=2) + "\n"


def stage_desktop(app: Path, platform: str, modules: dict[str, Path], released: bool) -> None:
    host, host_src, host_ver = build_host(platform, released)
    rend, _, rend_ver = fetch_renderer(platform, released)
    win = platform == "windows"
    places = {g["id"]: f"cores/{g['id']}/{modules[g['id']].name}" for g in GAMES}
    for d in ("bin", "launcher", "eop/bin" if win else "eop/lib"):
        (app / d).mkdir(parents=True)
    shutil.copy2(host, app / "bin" / host.name)
    for g in GAMES:
        (app / places[g["id"]]).parent.mkdir(parents=True)
        shutil.copy2(modules[g["id"]], app / places[g["id"]])
        if extra_code(g):
            (app / "cores" / g["id"] / "rel-images.txt").write_text("\n".join(extra_code(g)) + "\n", encoding="utf-8")
    shutil.copy2(ROOT / "launcher/icon.png", app / "launcher/icon.png")
    libs = sorted(rend.rglob("*.dll")) if win else sorted(rend.rglob("libsagas_live_graphics.so"))[:1]
    if not any(p.stem == "libsagas_live_graphics" for p in libs):
        raise BuildError("the renderer release has no libsagas_live_graphics library")
    for p in libs:
        shutil.copy2(p, app / ("eop/bin" if win else "eop/lib") / p.name)
    for name in ("README.md", "REQUIREMENTS.txt", "LICENSE"):
        if (rend / name).is_file():
            shutil.copy2(rend / name, app / "eop" / name)
    if (rend / "share/eye-of-providence").is_dir():
        shutil.copytree(rend / "share/eye-of-providence", app / "eop/share/eye-of-providence")
    shutil.copytree(host_src, app / "Kami-No-Shinden", ignore=shutil.ignore_patterns("build", ".git", "__pycache__"))
    shutil.copy2(ROOT / "LICENSE", app / "LICENSE")
    shutil.copytree(ROOT / "LICENSES", app / "LICENSES")
    (app / "launcher/game.json").write_text(game_json(places, modules, host_ver, rend_ver), encoding="utf-8")
    (app / "PROVENANCE.md").write_text(
        f"# {PORT['title']} ({', '.join(g['id'] for g in GAMES)})\n\n- License: GPL-3.0-only (see LICENSE)\n- Game data: none. Use your own disc.\n"
        f"- Host: Kami-No-Shinden ({host_ver}), source in Kami-No-Shinden/\n- Renderer: Eye of Providence ({rend_ver})\n", encoding="utf-8")


def fill(text: str, **values: str) -> str:
    for k, v in values.items():
        text = text.replace(f"__{k}__", v)
    return text


def package_desktop(platform: str, modules: dict[str, Path], released: bool) -> Path:
    """The launcher with the whole program behind it, in one file."""
    need("zstd")
    sys.path.insert(0, str(ROOT / "tools"))
    import onefile
    final = DIST / f"{PORT['slug']}-{platform}-x86_64.{'exe' if platform == 'windows' else 'run'}"
    launcher = build_launcher(platform)
    with tempfile.TemporaryDirectory(dir=WORK) as tmp:
        app = Path(tmp) / "app"
        stage_desktop(app, platform, modules, released)
        if platform == "windows":
            onefile.no_console(app / "bin/kami-gc.exe")
        say(f"Packing {final.name}")
        onefile.write(launcher, app, {"title": PORT["title"], "slug": PORT["slug"], "id": FIRST, "version": PORT["version"]}, final)
    if platform == "linux":
        run([final, "--check"], stdout=subprocess.DEVNULL, env={**os.environ, "TNRP_CACHE_DIR": str(WORK / "check-cache")})
    return final


def find_ndk() -> Path:
    places = [Path(os.environ[k]) for k in ("ANDROID_NDK", "ANDROID_NDK_HOME", "ANDROID_NDK_ROOT") if os.environ.get(k)]
    for pattern in ("toolchains/android-ndk-*", "ndk/android-ndk-*", "Android/Sdk/ndk/*"):
        places += sorted(Path.home().glob(pattern), reverse=True)
    ndk = next((p for p in places if (p / "build/cmake/android.toolchain.cmake").is_file()), None)
    if ndk is None:
        raise BuildError("the Android NDK isn't installed. Set ANDROID_NDK to its folder")
    return ndk


def signing_key() -> tuple[Path, str]:
    """Your own Android signing key. Keep it: an update only installs over a build signed with the same key."""
    if os.environ.get("ANDROID_KEYSTORE"):
        return Path(os.environ["ANDROID_KEYSTORE"]), os.environ.get("ANDROID_KEYSTORE_PASSWORD", "")
    folder = WORK / "android-signing"
    ks, pw = folder / "signing.keystore", folder / "password.txt"
    if not ks.is_file():
        need("keytool")
        folder.mkdir(parents=True, exist_ok=True)
        folder.chmod(0o700)
        pw.write_text(secrets.token_urlsafe(24))
        run(["keytool", "-genkeypair", "-keystore", ks, "-storepass", pw.read_text(), "-keypass", pw.read_text(), "-alias", "port",
             "-keyalg", "RSA", "-keysize", "3072", "-validity", "20000", "-dname", f"CN={PORT['slug']} port"], stderr=subprocess.DEVNULL)
        say(f"Made a new Android signing key in {folder.relative_to(ROOT)}. Keep it if you plan to publish updates.")
    return ks, pw.read_text()


def package_android(modules: dict[str, Path], released: bool) -> Path:
    need("cmake", "ninja", "javac", "java")
    _, host_arc, host_commit, host_ver = fetch_source("host", released)
    _, rend_arc, rend_ver = fetch_renderer("android", released)
    key, password = signing_key()
    final = DIST / f"{PORT['slug']}-android-arm64.apk"
    with tempfile.TemporaryDirectory(dir=WORK) as tmp:
        bundle = Path(tmp) / "bundle"
        shutil.copytree(ROOT / "android", bundle)
        strings = ET.parse(bundle / "res/values/strings.xml")
        for el in strings.getroot():
            if el.get("name") in ("eop_version", "kami_version"):
                el.text = rend_ver if el.get("name") == "eop_version" else host_ver
            elif el.get("name") == "game_rels":
                for item, g in zip(el, GAMES):
                    item.text = " ".join(extra_code(g))
        strings.write(bundle / "res/values/strings.xml", encoding="utf-8", xml_declaration=True)
        (bundle / "assets").mkdir()
        places = {g["id"]: f"lib/arm64-v8a/lib{g['id']}.so" for g in GAMES}
        (bundle / "assets/game.json").write_text(game_json(places, modules, host_ver, rend_ver), encoding="utf-8")
        shutil.copy2(key, bundle / "signing.keystore")
        say("Building the part of the app that opens discs")
        with zipfile.ZipFile(rend_arc) as z:
            (Path(tmp) / "libSDL3.so").write_bytes(z.read(next(n for n in z.namelist() if n.endswith("arm64-v8a/libSDL3.so"))))
        pin = VERSIONS["sdl3"]
        sdl = unpack(download(pin["url"], STACK / f"SDL3-{pin['version']}.tar.gz", pin["sha256"]), STACK / f"SDL3-{pin['version']}")
        (bundle / "extra_libs").mkdir()
        run(["bash", ROOT / "launcher/android/build_import.sh", find_ndk(), sdl / "include", Path(tmp) / "libSDL3.so", bundle / "extra_libs/libtnrp_import.so"])
        tgz = Path(tmp) / "bundle.tar.gz"
        with tarfile.open(tgz, "w:gz") as t:
            for p in sorted(bundle.iterdir()):
                t.add(p, p.name)
        say("Building the .apk")
        tool("android_build.py", {
            "work_dir": str(Path(tmp) / "apk"), "pid_file": str(Path(tmp) / "pid"), "bundle_tgz": str(tgz), "eop_zip": str(rend_arc),
            "kami_tgz": str(host_arc), "kami_commit": host_commit, "kami_cache_dir": str(WORK / "host/android"),
            "cores": {Path(places[k]).name: str(m) for k, m in modules.items()}, "app_package": PORT["android_package"], "ks_alias": "port",
            "ks_pass": password, "output_apk": str(final)}, "@RC_ADONE|")
    final.with_name(final.name + ".idsig").unlink(missing_ok=True)      # only used for streamed installs
    return final


# ---------------------------------------------------------------------------------------------- commands
def check() -> None:
    run([sys.executable, "-B", ROOT / "tools/audit.py", ROOT, "--skip", "work", "--skip", "dist", "--art", ROOT / "tools/known_art.json"])


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("step", choices=("fetch", "host", "launcher", "module", "package", "check"))
    ap.add_argument("--disc", type=Path, action="append", help="your own disc image (ISO, GCM, NKit, RVZ, WIA, CISO, GCZ, ZIP, 7z or RAR); once for each game")
    ap.add_argument("--platform", choices=(*PLATFORMS, "all"), default="linux")
    ap.add_argument("--as-released", action="store_true", help="use the versions in versions.json instead of the newest")
    ap.add_argument("--jobs", type=int, default=os.cpu_count() or 4)
    a = ap.parse_args()
    if a.step == "check":
        check()
        return 0
    if a.step in ("module", "package") and not a.disc:
        ap.error(f"{a.step} needs --disc with your own copy of the game")
    WORK.mkdir(exist_ok=True)
    t0 = time.monotonic()
    discs = {game["id"]: (game, image) for game, image in map(open_disc, a.disc or ())}
    if a.step == "package" and (lost := [g["title"] for g in GAMES if g["id"] not in discs]):
        raise BuildError(f"this port also needs your disc of {' and '.join(lost)}. Give each one with --disc.")
    for plat in PLATFORMS if a.platform == "all" else (a.platform,):
        if a.step == "fetch":
            fetch_source("host", a.as_released)
            fetch_source("lifter", a.as_released)
            fetch_renderer(plat, a.as_released)
        elif a.step == "host":
            if plat == "android":
                print("The Android host is built with the .apk.")
            else:
                print(build_host(plat, a.as_released)[0])
        elif a.step == "launcher":
            print("The Android launcher is built with the .apk." if plat == "android" else build_launcher(plat))
        else:
            modules = {k: build_module(plat, game, image, a.as_released, a.jobs) for k, (game, image) in discs.items()}
            if a.step == "module":
                print("\n".join(map(str, modules.values())))
                continue
            DIST.mkdir(exist_ok=True)
            out = package_android(modules, a.as_released) if plat == "android" else package_desktop(plat, modules, a.as_released)
            why = subprocess.run([sys.executable, "-B", ROOT / "tools/package_check.py", "--remove", out, plat,
                                  *(x for k, m in modules.items() for x in (k, sha256(m)))], capture_output=True, text=True)
            if why.returncode:
                raise BuildError(f"the {plat} package could not start the game, so it was deleted: {(why.stdout or why.stderr).strip()}")
            print(f"{out}  ({out.stat().st_size / 1048576:.1f} MB, SHA-256 {sha256(out)})")
    say(f"Finished in {time.monotonic() - t0:.0f} s")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except BuildError as e:
        sys.exit(f"build.py: {e}")
    except urllib.error.URLError as e:
        sys.exit(f"build.py: GitHub couldn't be reached ({e}). Files already in work/stack are reused with --as-released.")
