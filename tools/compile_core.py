# SPDX-License-Identifier: GPL-3.0-only
"""Compile one core from the portable C code of a lift: compile_core.py SETTINGS.json, on the machine that builds it.

The same way for Linux, Android and Windows: every C file becomes LLVM code with the optimizer off, is then optimized on its own (with
the profile when there is one), and everything is linked with ThinLTO. A game's extra modules are linked each on their own first and get
their prefix there, because two modules may use the same names.
"""
import concurrent.futures
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tarfile
import threading
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import kami_core_id  # noqa: E402
import kept_registers  # noqa: E402
import turns  # noqa: E402

HERE = Path(__file__).resolve().parent
cfg = json.loads(Path(sys.argv[1]).read_text(encoding="utf-8"))
system: str = cfg["system"]                     # linux | android | windows
mode: str = cfg["mode"]                         # plain | count (with counters in it) | profile (optimized with a profile)
recipe: dict = cfg["recipe"]
work, out = Path(cfg["work"]), Path(cfg["output"])
for_bolt = bool(cfg.get("for_bolt"))            # BOLT comes next: it can't use functions the compiler has already cut in two
locks = Path(cfg["turns"])
locks.mkdir(parents=True, exist_ok=True)
jobs = min(int(cfg.get("jobs") or 128), turns.places())
t0 = time.monotonic()


def say(text: str) -> None:
    print(text, flush=True)


def step(stage: str, done: int, total: int, text: str) -> None:
    say(f"@RC_XPROG|{stage}|{done}|{total}|{int(time.monotonic() - t0)}|{text}")


def find_tools() -> tuple[Path, Path]:
    """The compiler for this system and the folder its other tools are in."""
    home = Path.home()
    if system == "linux":
        cc = shutil.which("clang-20")
        if not cc or not shutil.which("ld.lld-20"):
            raise SystemExit("clang-20 and ld.lld-20 are both needed on this machine")
        return Path(cc), Path(cc).resolve().parent
    if system == "android":
        roots = [Path(os.environ[k]) for k in ("ANDROID_NDK", "ANDROID_NDK_HOME") if os.environ.get(k)]
        for pat in ("toolchains/android-ndk-*", "ndk/android-ndk-*", "Android/Sdk/ndk/*"):
            roots.extend(sorted(home.glob(pat), reverse=True))
        roots.extend(sorted(Path("/opt").glob("android-ndk*"), reverse=True))
        folders = [r / "toolchains/llvm/prebuilt/linux-x86_64/bin" for r in roots]
        names = [f"aarch64-linux-android{api}-clang" for api in (30, 31, 32, 33, 34, 35, 29)]
        missing = "The Android NDK (r29 or newer) is not on this machine"
    else:
        roots = [Path(os.environ["LLVM_MINGW"])] if os.environ.get("LLVM_MINGW") else []
        for pat in ("toolchains/llvm-mingw-*", "llvm-mingw-*"):
            roots.extend(sorted(home.glob(pat), reverse=True))
        roots.extend(sorted(Path("/opt").glob("llvm-mingw*"), reverse=True))
        folders = [r / "bin" for r in roots]
        names = ["x86_64-w64-mingw32-clang"]
        missing = "The Windows compiler (llvm-mingw) is not on this machine"
    hit = next((f / n for f in folders for n in names if os.access(f / n, os.X_OK)), None) or next(filter(None, map(shutil.which, names)), None)
    if not hit:
        raise SystemExit(missing)
    return Path(hit), Path(hit).parent


cc, tools = find_tools()


def tool(name: str) -> str:
    """An LLVM tool that belongs to this compiler."""
    p = tools / name
    hit = str(p) if p.is_file() else shutil.which(f"{name}-20") or shutil.which(name)
    if not hit:
        raise SystemExit(f"{name} is not on this machine")
    return hit


def run(cmd: list[str], what: str, cwd: Path) -> str:
    r = subprocess.run([str(c) for c in cmd], cwd=cwd, capture_output=True, text=True, errors="replace")
    if r.returncode:
        raise SystemExit(f"{what} failed: {(r.stderr or r.stdout or f'exit {r.returncode}').strip()[-700:]}")
    return r.stdout


def make_portable(src: Path) -> None:
    """Older lifts hold back an optimization with an instruction only x86 has. Changed in this copy, for ARM."""
    f = src / "funcs/sagas_dc.h"
    if not f.is_file():
        return
    text = f.read_text(encoding="utf-8", errors="replace")
    barrier = re.compile(r'__asm__\s*\(\s*""\s*:\s*"\+x"\s*\((\w+)\)\s*\)')
    if "define NIMBUS_FP_BARRIER" in text or not (barrier.search(text) or "*output = negative ? -r : r;" in text):
        return
    text = barrier.sub(r"NIMBUS_FP_BARRIER(\1)", text).replace("*output = negative ? -r : r;", "NIMBUS_FP_BARRIER(r); *output = negative ? -r : r;")
    f.write_text("#ifndef NIMBUS_FP_BARRIER\n#if defined(__x86_64__) || defined(__i386__)\n#define NIMBUS_FP_BARRIER(v) __asm__(\"\" : \"+x\"(v))\n"
                 "#elif defined(__aarch64__)\n#define NIMBUS_FP_BARRIER(v) __asm__(\"\" : \"+w\"(v))\n#else\n"
                 "#define NIMBUS_FP_BARRIER(v) __asm__(\"\" : \"+g\"(v))\n#endif\n#endif\n" + text, encoding="utf-8")


class Image:
    """One part of the game: the main program ("" as its prefix) or a module."""

    def __init__(self, folder: str, prefix: str):
        self.prefix, self.folder = prefix, folder
        self.src = work / folder
        self.plan = json.loads((self.src / "build.json").read_text(encoding="utf-8"))
        self.units = [str(u) for u in self.plan["units"]]
        self.flags = [f for f in self.plan["flags"] if f not in recipe.get("drop", ())]
        # The main program is compiled from inside its folder, as every profile made so far expects. A module's files carry its folder in
        # their name: the profile tells functions of the same name apart by the file they are in.
        self.cwd = self.src if not prefix else work
        if prefix:
            self.units = [f"{folder}/{u}" for u in self.units]
            self.flags = [f"-I{folder}/{f[2:]}" if f.startswith("-I") and not f.startswith("-I/") else f for f in self.flags]


step("unpack", 0, 1, "Unpacking the game's C code")
with tarfile.open(cfg["source"], "r:gz") as tf:
    tf.extractall(work, filter="data")
images = [Image("source", "")] + [Image(str(m["source"]), str(m["prefix"])) for m in cfg.get("modules") or []]
LAN_ID, lan_ids = "nimbus_core_build_id_v1", {}
for im in images:
    if cfg.get("runtime") and (im.src / "cpu/include/nimbus_cpu.h").is_file():
        with tarfile.open(cfg["runtime"], "r:gz") as tf:
            tf.extractall(im.src / "cpu", filter="data")
    if (im.src / "module.c").is_file() and str(im.plan.get("target") or "gc") == "gc":
        # LAN play compares this: two devices may play together when their cores come from the same C code, built the same way. The three
        # systems build it the same way, so what's different about ARM comes after.
        lan_ids[im.prefix] = kami_core_id.stamp(cfg["source"], im.src, optimization="c19b", psfast=True, fastmem="-DNIMBUS_NO_FASTMEM" not in im.plan["flags"])
    if system == "android":
        make_portable(im.src)
main = images[0]
say(f"[compile] {system}, {mode}{', BOLT comes next' if for_bolt else ''}, compiler {cc}, {jobs} at once"
    + (f", newest runtime {cfg['runtime_label']}" if cfg.get("runtime") else "")
    + (f", {len(images) - 1} modules" if len(images) > 1 else ""))

parse_extra: list[str] = []
if system == "android":     # every variable is expected inside this library. stderr is the one that comes from libc: a weak reference stays indirect
    (work / "arm_force.h").write_text("#pragma weak stderr\n")
    parse_extra = ["-include", str(work / "arm_force.h")]
profile_flags: list[str] = []
if mode == "count":
    main.units.append(str(HERE / "prof_shim.c"))
    profile_flags = ["-fprofile-generate"]
elif mode == "profile":
    profile_flags = [f"-fprofile-use={cfg['profile']}"]
if system == "android" or for_bolt:
    main.units.append(str(HERE / "bolt_hooks.c"))
quiet = ["-Wno-profile-instr-unprofiled", "-Wno-profile-instr-out-of-date"] if mode == "profile" else []
cut = list(recipe.get("split", ())) if mode == "profile" and not for_bolt else []

total, done, cached_n, lock = sum(len(im.units) for im in images), 0, 0, threading.Lock()
objects = work / "obj"
obj_cache = Path(cfg["obj_cache"]) if cfg.get("obj_cache") else None
if obj_cache:
    obj_cache.mkdir(parents=True, exist_ok=True)
    # Keyed by compiler, source archive, runtime overlay, profile, system, mode, for_bolt, and recipe so resumed builds reuse valid .o files safely
    _ch = hashlib.sha256(json.dumps({
        "cc": str(cc), "system": system, "mode": mode, "for_bolt": for_bolt, "recipe": recipe,
        "source": Path(cfg["source"]).name, "runtime": Path(cfg["runtime"]).name if cfg.get("runtime") else "",
        "profile": Path(cfg["profile"]).name if cfg.get("profile") else "",
    }, sort_keys=True).encode("utf-8")).hexdigest()[:20]
    cache_bucket = obj_cache / _ch
    cache_bucket.mkdir(parents=True, exist_ok=True)
else:
    cache_bucket = None


def compile_one(item: tuple[Image, int, str]) -> Path:
    global done, cached_n
    im, idx, unit = item
    obj = objects / (im.prefix or "main") / f"part{idx:05d}.o"
    llvm = obj.with_suffix(".bc")
    lto = not im.prefix or system != "windows"      # Windows can't link a module on its own first, so its files are finished here
    second = [*recipe["bitcode"], *cut, *profile_flags, *quiet]
    if not lto:
        second = [f for f in second if not f.startswith("-flto")]
    hit_path = None
    if cache_bucket is not None:
        uk = hashlib.sha256(f"{im.prefix}|{unit}|{im.flags}|{second}".encode("utf-8")).hexdigest()[:24]
        hit_path = cache_bucket / f"{uk}.o"
        if hit_path.is_file() and hit_path.stat().st_size > 0:
            shutil.copy2(hit_path, obj)
            with lock:
                done += 1
                cached_n += 1
                if done == total or done % max(1, min(5, total // 40)) == 0:
                    step("compile", done, total, f"Compiled {done} of {total} files ({cached_n} resumed)")
            return obj
    with turns.place(locks, turns.places()):
        run([cc, *im.flags, *recipe["parse"], *parse_extra, "-c", unit, "-o", llvm], f"Compiling {unit}", im.cwd)
        run([cc, *second, "-c", llvm, "-o", obj], f"Optimizing {unit}", im.cwd)
    llvm.unlink()
    if hit_path is not None:
        part_c = hit_path.with_suffix(f".{os.getpid()}-{threading.get_ident():x}.part")
        try:
            shutil.copy2(obj, part_c)
            os.replace(part_c, hit_path)
        except OSError:
            part_c.unlink(missing_ok=True)
    with lock:
        done += 1
        if done == total or done % max(1, min(5, total // 40)) == 0:
            suffix = f" ({cached_n} resumed)" if cached_n else ""
            step("compile", done, total, f"Compiled {done} of {total} files{suffix}")
    return obj


for im in images:
    (objects / (im.prefix or "main")).mkdir(parents=True, exist_ok=True)
with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as pool:
    built = list(pool.map(compile_one, [(im, i, u) for im in images for i, u in enumerate(im.units)]))
parts = {im.prefix: built[a:b] for im, a, b in
         ((im, sum(len(x.units) for x in images[:k]), sum(len(x.units) for x in images[:k + 1])) for k, im in enumerate(images))}


def strong_symbols(im: Image) -> list[Path]:
    """Windows: a symbol that is only weak in a finished object is not found from outside. One file gives the module's Direct GX state real ones."""
    header = im.src / "nimbus_hand_gx.h"
    if not header.is_file():
        return []
    folder = objects / f"{im.prefix}strong"
    folder.mkdir()
    (folder / "strong.h").write_text(header.read_text(encoding="utf-8").replace("__attribute__((weak, ", "__attribute__(("), encoding="utf-8")
    (folder / "strong.c").write_text('#include "generated.h"\n#include "strong.h"\n', encoding="utf-8")
    obj = folder / "strong.o"
    run([cc, *im.flags, f"-I{folder}", *[f for f in recipe["bitcode"] if not f.startswith("-flto")], "-c", folder / "strong.c", "-o", obj],
        f"Compiling the state of module {im.prefix}", im.cwd)
    return [obj]


def prefix_symbols(im: Image, files: list[Path]) -> None:
    """Give every symbol a module defines its prefix, in all of its objects."""
    names: set[str] = set()
    for k in range(0, len(files), 200):
        for ln in run([tool("llvm-nm"), "--defined-only", "--extern-only", *files[k:k + 200]], "Reading a module's symbols", work).splitlines():
            f = ln.split()
            if len(f) >= 3 and not f[-1].startswith(("__start_", "__stop_")):
                names.add(f[-1])
    lst = objects / f"{im.prefix}names.txt"
    lst.write_text("".join(f"{n} {im.prefix}{n}\n" for n in sorted(names)), encoding="utf-8")
    with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as pool:
        list(pool.map(lambda o: run([tool("llvm-objcopy"), f"--redefine-syms={lst}", o], f"Naming module {im.prefix}", work), files))


lld = [f"--ld-path={shutil.which('ld.lld-20')}"] if system == "linux" else []
link_flags = [f.replace("{jobs}", str(jobs)) for f in recipe["link"]] + profile_flags
if cut:
    link_flags += recipe.get("split_link", [])
if for_bolt:
    link_flags += recipe.get("bolt_link", [])
out.parent.mkdir(parents=True, exist_ok=True)
with turns.alone(locks, "Linking"):
    ready = list(parts[""])
    for k, im in enumerate(images[1:], 1):
        step("link", k, len(images), f"Linking module {im.prefix.rstrip('_')} ({k} of {len(images) - 1})")
        files = parts[im.prefix]
        if system == "windows":
            files = [*files, *strong_symbols(im)]
        else:
            joined = objects / f"{im.prefix}image.o"
            # The counters' runtime comes in once, with the last link. With a copy in every module they all handed out the same
            # memory for their lists, and the training of a game with several modules could run in a circle for ever.
            use = profile_flags if mode != "count" else []
            run([cc, *lld, "-r", "-nostdlib", *[f for f in recipe["bitcode"] if f.startswith(("-O", "-m", "-flto", "-fPI", "-fdirect"))],
                 *recipe.get("module_link", []), *use, "-o", joined, *files], f"Linking module {im.prefix}", work)
            files = [joined]
        prefix_symbols(im, files)
        ready += files
    step("link", len(images), len(images), f"Linking {out.name}")
    cmd = [cc, *lld, *link_flags]
    if system == "windows":     # an exact list of what the host looks up: Windows doesn't export weak symbols by itself
        data, code = set(cfg["abi_data"]), set(cfg["abi_func"]) | {e for im in images for e in im.plan.get("exports") or []}
        prefixes = [im.prefix for im in images if im.prefix]
        found: dict[str, bool] = {}
        for k in range(0, len(ready), 200):
            for ln in run([tool("llvm-nm"), "--defined-only", "--no-sort", *ready[k:k + 200]], "Reading the core's symbols", work).splitlines():
                f = ln.split()
                if len(f) < 3:
                    continue
                base = next((f[-1][len(p):] for p in prefixes if f[-1].startswith(p)), f[-1])
                if base in data or base in code:
                    found[f[-1]] = base in data
        if lost := [p + LAN_ID for p in lan_ids if p + LAN_ID not in found]:
            raise SystemExit(f"The core lacks {', '.join(lost[:5])}")
        (work / "exports.def").write_text("EXPORTS\n" + "".join(f"  {n}{' DATA' if d else ''}\n" for n, d in sorted(found.items())), encoding="utf-8")
        cmd += ["-o", out, *ready, work / "exports.def", "-lm"]
    else:
        if str(main.plan.get("target") or "gc") in ("gc", "gba"):       # nothing may be missing. PSP cores take symbols from their host
            cmd.append("-Wl,-z,defs")
        cmd += ["-o", out, *ready, "-lm"]
    run(cmd, "Linking", main.src)

if system != "windows":
    public = {ln.split()[-1] for ln in run([tool("llvm-nm"), "-D", "--defined-only", out], "Checking the core", work).splitlines() if ln.split()}
    lost = [im.prefix + e for im in images for e in [*(im.plan.get("exports") or []), *([LAN_ID] if im.prefix in lan_ids else [])] if im.prefix + e not in public]
    if lost:
        raise SystemExit(f"The core lacks {', '.join(lost[:5])}")
if system == "android":
    rows = [ln.split() for ln in run([tool("llvm-readelf"), "--dyn-syms", "-W", out], "Checking the core", work).splitlines()]
    foreign = [r[7] for r in rows if len(r) > 7 and r[6] == "UND" and r[3] == "OBJECT" and not r[7].startswith("stderr")]
    if foreign:
        raise SystemExit(f"The core expects variables from outside, which it can't reach on Android: {', '.join(foreign[:5])}")
    if str(main.plan.get("target") or "gc") == "gc" and len({n for n in public if re.fullmatch(r"nimbus_ppc_mem_(?:read|write)\d+_slow", n)}) != 8:
        raise SystemExit("The core lacks its memory access functions")

if system != "android" and (why := kept_registers.problem(out)):
    raise SystemExit(f"This core can't be used: {why}")

h = hashlib.sha256()
with out.open("rb") as f:
    while b := f.read(4 << 20):
        h.update(b)
shutil.rmtree(objects, ignore_errors=True)
if lan_ids:
    say(f"[compile] LAN ID {hashlib.sha256(''.join(p + lan_ids[p] for p in sorted(lan_ids)).encode()).hexdigest()[:16]}: the same on every system")
say(f"@RC_TOOLS|{tools}")
say(f"@RC_XDONE|{h.hexdigest()}|{out.stat().st_size}|{int(time.monotonic() - t0)}")
