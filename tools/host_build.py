#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Compiles the host for Linux or Windows. Started by build.py.
import hashlib, json, os, shutil, subprocess, sys, tarfile
from pathlib import Path

cfg = json.loads(sys.argv[1])
plat = cfg["platform"]
src_tgz = Path(cfg["source_tgz"])
work = Path(cfg["work_dir"])
out_bin = Path(cfg["output_bin"])
work.mkdir(parents=True, exist_ok=True)
src_extract = work / "src"
src_extract.mkdir(parents=True, exist_ok=True)
with tarfile.open(src_tgz, "r:*") as tf:
    tf.extractall(src_extract, filter="data")
kids = [p for p in src_extract.iterdir() if p.is_dir()]
kami = kids[0] if len(kids) == 1 and (kids[0] / "CMakeLists.txt").is_file() else src_extract
if not (kami / "CMakeLists.txt").is_file():
    raise SystemExit("CMakeLists.txt missing in Kami-No-Shinden tarball")

jobs = str(os.cpu_count() or 4)
out_bin.parent.mkdir(parents=True, exist_ok=True)

if plat == "linux":
    bld = work / "build"
    subprocess.run(["cmake", "-S", str(kami), "-B", str(bld),
                    "-DCMAKE_BUILD_TYPE=Release", "-DBUILD_TESTING=ON"], check=True)
    subprocess.run(["cmake", "--build", str(bld), "-j", jobs], check=True)
    subprocess.run(["ctest", "--test-dir", str(bld), "--output-on-failure"], check=True)
    exe = bld / "kami-gc"
    shutil.copy2(exe, out_bin)
    strip = shutil.which("strip")
    if strip:
        subprocess.run([strip, "--strip-unneeded", str(out_bin)], check=False)
elif plat == "windows":
    home = Path.home()
    roots = []
    if os.environ.get("LLVM_MINGW"):
        roots.append(Path(os.environ["LLVM_MINGW"]))
    for pat in ("toolchains/llvm-mingw-*", "llvm-mingw-*"):
        roots.extend(sorted(home.glob(pat), reverse=True))
    roots.extend(sorted(Path("/opt").glob("llvm-mingw*"), reverse=True))
    cc = cxx = strip = None
    for r in roots:
        c = r / "bin/x86_64-w64-mingw32-clang"
        x = r / "bin/x86_64-w64-mingw32-clang++"
        if c.is_file() and x.is_file():
            cc, cxx = str(c), str(x)
            st = r / "bin/x86_64-w64-mingw32-strip"
            strip = str(st) if st.is_file() else str(r / "bin/llvm-strip")
            break
    if not cc:
        cc = shutil.which("x86_64-w64-mingw32-clang")
        cxx = shutil.which("x86_64-w64-mingw32-clang++")
        strip = shutil.which("x86_64-w64-mingw32-strip") or shutil.which("llvm-strip")
    if not cc or not cxx:
        raise SystemExit("the Windows compiler isn't on this machine. Under This machine or Build machines there is a button that downloads it")

    obj = work / "obj"
    obj.mkdir(parents=True, exist_ok=True)
    hashi = kami / "third_party/hashi/components"
    inc = ["-I", str(kami / "src"), "-I", str(hashi / "gc-dev/include"), "-I", str(hashi / "gc-cheats/include")]
    subprocess.run([cc, "-std=c11", "-O2", "-DNDEBUG", *inc, "-c", str(hashi / "gc-dev/src/gc_dev.c"), "-o", str(obj / "gc_dev.o")], check=True)
    subprocess.run([cc, "-std=c11", "-O2", "-DNDEBUG", *inc, "-c", str(hashi / "gc-cheats/src/gc_cheats.c"), "-o", str(obj / "gc_cheats.o")], check=True)
    for s in sorted((kami / "src").glob("*.cpp")):
        subprocess.run([cxx, "-std=c++17", "-O3", "-DNDEBUG", *inc, "-c", str(s), "-o", str(obj / f"{s.stem}.o")], check=True)
    # Windows hands a program its paths as UTF-8 only when it asks for that. Without it nothing below a user name like José can be opened
    # (app.manifest of the Nimbus 2.4 build for Windows).
    (work / "app.manifest").write_text("""<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<assembly xmlns="urn:schemas-microsoft-com:asm.v1" manifestVersion="1.0">
 <trustInfo xmlns="urn:schemas-microsoft-com:asm.v3"><security><requestedPrivileges><requestedExecutionLevel level="asInvoker" uiAccess="false"/></requestedPrivileges></security></trustInfo>
 <application xmlns="urn:schemas-microsoft-com:asm.v3"><windowsSettings>
  <activeCodePage xmlns="http://schemas.microsoft.com/SMI/2019/WindowsSettings">UTF-8</activeCodePage>
  <longPathAware xmlns="http://schemas.microsoft.com/SMI/2016/WindowsSettings">true</longPathAware>
 </windowsSettings></application>
</assembly>
""", encoding="utf-8")
    (work / "app.rc").write_text('1 24 "app.manifest"\n', encoding="utf-8")
    subprocess.run([str(Path(cc).with_name("x86_64-w64-mingw32-windres")), "app.rc", "-O", "coff", "-o", str(obj / "app_manifest.o")], cwd=work, check=True)
    objs = sorted(str(p) for p in obj.glob("*.o"))
    subprocess.run([
        cxx, "-static", "-Wl,--image-base,0x180000000", "-Wl,--dynamicbase", "-Wl,--high-entropy-va",
        "-o", str(out_bin), *objs, "-lws2_32",
    ], check=True)
    if strip and Path(strip).is_file():
        subprocess.run([strip, "--strip-unneeded", str(out_bin)], check=False)
else:
    raise SystemExit(f"Unsupported kami platform: {plat}")

h = hashlib.sha256()
with out_bin.open("rb") as f:
    while b := f.read(4 << 20):
        h.update(b)
print(f"@RC_KDONE|{h.hexdigest()}|{out_bin.stat().st_size}", flush=True)
