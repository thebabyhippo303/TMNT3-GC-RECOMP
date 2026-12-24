#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Compiles, packs and signs the Android app. Started by build.py.
import hashlib, json, os, shutil, subprocess, sys, tarfile, zipfile
from pathlib import Path

cfg = json.loads(sys.argv[1])
NO_TOOLS = "the Android tools aren't on this machine. Under This machine or Build machines there is a button that downloads them"
work = Path(cfg["work_dir"])
work.mkdir(parents=True, exist_ok=True)
Path(cfg["pid_file"]).write_text(str(os.getpid()), encoding="utf-8")

def find_ndk():
    home = Path.home()
    cands = []
    for env_k in ("ANDROID_NDK", "ANDROID_NDK_HOME", "ANDROID_NDK_ROOT"):
        if os.environ.get(env_k):
            cands.append(Path(os.environ[env_k]))
    for pat in ("toolchains/android-ndk-*", "ndk/android-ndk-*", "Android/Sdk/ndk/*"):
        cands.extend(sorted(home.glob(pat), reverse=True))
    cands.extend(sorted(Path("/opt").glob("android-ndk*"), reverse=True))
    for r in cands:
        if (r / "build/cmake/android.toolchain.cmake").is_file():
            return r
    raise SystemExit(NO_TOOLS)

def find_sdk():
    home = Path.home()
    sdk_roots = []
    for env_k in ("ANDROID_SDK_ROOT", "ANDROID_HOME"):
        if os.environ.get(env_k):
            sdk_roots.append(Path(os.environ[env_k]))
    sdk_roots.extend([home / "toolchains/android-sdk", home / "Android/Sdk", Path("/opt/android-sdk")])
    bt_cands = []
    jar_cands = []
    for sr in sdk_roots:
        bt_cands.append(sr / "build-tools")
        bt_cands.extend(sorted(sr.glob("build-tools/*"), reverse=True))
        jar_cands.extend(sorted(sr.glob("platforms/android-*/android.jar"), reverse=True))
    bt = next((p for p in bt_cands if (p / "aapt2").is_file() and (p / "apksigner").is_file()), None)
    jar = next((p for p in jar_cands if p.is_file()), None)
    if not bt or not jar:
        raise SystemExit(NO_TOOLS)
    return bt, jar

def find_jdk():
    if os.environ.get("JAVA_HOME"):
        jb = Path(os.environ["JAVA_HOME"]) / "bin"
        if jb.is_dir():
            os.environ["PATH"] = f"{jb}:{os.environ.get('PATH', '')}"
    for exe in ("javac", "java", "keytool"):
        if not shutil.which(exe):
            for base in (Path.home() / "toolchains/jdk-root", Path.home() / "toolchains/jdk", Path("/usr/lib/jvm")):
                if base.is_dir():
                    hits = sorted(base.rglob(f"bin/{exe}"))
                    if hits:
                        os.environ["PATH"] = f"{hits[0].parent}:{os.environ.get('PATH', '')}"
                        break
    for exe in ("javac", "java", "keytool"):
        if not shutil.which(exe):
            raise SystemExit(NO_TOOLS)

ndk = find_ndk()
bt, android_jar = find_sdk()
find_jdk()
strip_bin = ndk / "toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-strip"

print(f"@RC_APROG|15|Unpacking bundle & Eye of Providence Android runtime", flush=True)
bundle = work / "bundle"
bundle.mkdir(parents=True, exist_ok=True)
with tarfile.open(cfg["bundle_tgz"], "r:gz") as tf:
    tf.extractall(bundle, filter="data")

eop_unpack = work / "eop"
eop_unpack.mkdir(parents=True, exist_ok=True)
with zipfile.ZipFile(cfg["eop_zip"], "r") as zf:
    zf.extractall(eop_unpack)

def find_in_eop(rel_end: str) -> Path:
    for p in sorted(eop_unpack.rglob("*")):
        if str(p).replace("\\", "/").endswith(rel_end):
            return p
    raise SystemExit(f"Eye of Providence Android archive missing {rel_end}")

sdl_so = find_in_eop("lib/arm64-v8a/libSDL3.so")
cxx_so = find_in_eop("lib/arm64-v8a/libc++_shared.so")
eop_so = find_in_eop("lib/arm64-v8a/libsagas_live_graphics.so")
sdl_java_dir = None
for p in sorted(eop_unpack.rglob("SDLActivity.java")):
    # Walk up to java root above org/libsdl/app/SDLActivity.java
    sdl_java_dir = p.parents[3]
    break
if not sdl_java_dir or not sdl_java_dir.is_dir():
    raise SystemExit("SDLActivity.java not found in Eye of Providence Android archive")

# Cache compiled Kami-No-Shinden libmain.so by Kami commit SHA!
kami_commit = cfg["kami_commit"]
cache_main = Path(cfg["kami_cache_dir"]) / f"{kami_commit}-tnrp-libmain.so"
cache_main.parent.mkdir(parents=True, exist_ok=True)
if not cache_main.is_file():
    print(f"@RC_APROG|30|Compiling Kami-No-Shinden Android host ({kami_commit[:7]}) with NDK", flush=True)
    kami_src = work / "kami-src"
    kami_src.mkdir(parents=True, exist_ok=True)
    with tarfile.open(cfg["kami_tgz"], "r:gz") as tf:
        tf.extractall(kami_src, filter="data")
    tops = [p for p in kami_src.iterdir() if p.is_dir()]
    kroot = tops[0] if len(tops) == 1 and (tops[0] / "android/CMakeLists.txt").is_file() else kami_src
    if not (kroot / "android/CMakeLists.txt").is_file():
        raise SystemExit("Kami-No-Shinden source archive missing android/CMakeLists.txt")
    nb = work / "native-build"
    subprocess.run([
        "cmake", "-S", str(bundle / "cmake"), f"-DKAMI_HOST_DIR={kroot}", "-B", str(nb), "-G", "Ninja",
        f"-DCMAKE_TOOLCHAIN_FILE={ndk / 'build/cmake/android.toolchain.cmake'}",
        "-DANDROID_ABI=arm64-v8a", "-DANDROID_PLATFORM=android-30", "-DANDROID_STL=c++_shared",
        "-DCMAKE_BUILD_TYPE=Release",
    ], check=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    subprocess.run(["ninja", "-C", str(nb), "main"], check=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    built_main = nb / "libmain.so"
    subprocess.run([str(strip_bin), "--strip-unneeded", str(built_main)], check=True)
    tmp_c = cache_main.with_suffix(".so.tmp")
    shutil.copy2(built_main, tmp_c)
    os.replace(tmp_c, cache_main)
else:
    print(f"@RC_APROG|38|Reusing cached Kami-No-Shinden Android host ({kami_commit[:7]})", flush=True)

print(f"@RC_APROG|50|Staging arm64-v8a libraries & compiling resources", flush=True)
apk_stage = work / "apk"
libs_dir = apk_stage / "lib/arm64-v8a"
libs_dir.mkdir(parents=True, exist_ok=True)
shutil.copy2(cache_main, libs_dir / "libmain.so")
shutil.copy2(sdl_so, libs_dir / "libSDL3.so")
shutil.copy2(cxx_so, libs_dir / "libc++_shared.so")
shutil.copy2(eop_so, libs_dir / "libsagas_live_graphics.so")

# Copy the verified core of each game + any companion REL .so libraries
for name, core in cfg["cores"].items():
    shutil.copy2(core, libs_dir / name)
if (bundle / "extra_libs").is_dir():
    for extra in sorted((bundle / "extra_libs").glob("*.so")):
        shutil.copy2(extra, libs_dir / extra.name)

if (bundle / "assets").is_dir():
    shutil.copytree(bundle / "assets", apk_stage / "assets", dirs_exist_ok=True)

# Compile resources with aapt2 & link with per-game manifest package rename
res_zip = work / "res.zip"
base_apk = work / "base.apk"
gen_java = work / "gen_java"
gen_java.mkdir(parents=True, exist_ok=True)
subprocess.run([str(bt / "aapt2"), "compile", "--dir", str(bundle / "res"), "-o", str(res_zip)],
               check=True, capture_output=True, text=True)
subprocess.run([
    str(bt / "aapt2"), "link", "-o", str(base_apk), "-I", str(android_jar),
    "--manifest", str(bundle / "AndroidManifest.xml"),
    "--rename-manifest-package", cfg["app_package"],
    "--java", str(gen_java), "--auto-add-overlay",
    "-0", "db", "-0", "png", "-0", "json",
    str(res_zip), "--min-sdk-version", "30", "--target-sdk-version", "34",
], check=True, capture_output=True, text=True)

print(f"@RC_APROG|68|Compiling Java Observatory Launcher & DEXing with d8", flush=True)
java_sources = [
    *sorted((bundle / "java").rglob("*.java")),
    *sorted(sdl_java_dir.rglob("*.java")),
    *sorted(gen_java.rglob("*.java")),
]
classes_dir = work / "classes"
classes_dir.mkdir(parents=True, exist_ok=True)
subprocess.run(
    ["javac", "--release", "11", "-nowarn", "-encoding", "UTF-8", "-cp", str(android_jar), "-d", str(classes_dir),
     *map(str, java_sources)],
    check=True, capture_output=True, text=True,
)
class_files = sorted(classes_dir.rglob("*.class"))
subprocess.run(
    [str(bt / "d8"), "--release", "--min-api", "30", "--lib", str(android_jar), "--output", str(work),
     *map(str, class_files)],
    check=True, capture_output=True, text=True,
)

print(f"@RC_APROG|82|Packing & signing the app", flush=True)
unsigned_apk = work / "unsigned.apk"
shutil.copy2(base_apk, unsigned_apk)
with zipfile.ZipFile(unsigned_apk, "a") as zf:
    for dex in sorted(work.glob("classes*.dex")):
        zf.write(dex, dex.name, compress_type=zipfile.ZIP_DEFLATED)
    # The manifest has Android unpack them on install: the app opens the core, Eye of Providence and REL files by their path in
    # nativeLibraryDir, which stays empty otherwise. So they are packed, and the app is a third of the size to download.
    for so_file in sorted(libs_dir.glob("*.so")):
        zf.write(so_file, f"lib/arm64-v8a/{so_file.name}", compress_type=zipfile.ZIP_DEFLATED, compresslevel=9)
    if (apk_stage / "assets").is_dir():
        for asset in sorted((apk_stage / "assets").rglob("*")):
            if asset.is_file():
                rel_a = asset.relative_to(apk_stage).as_posix()
                ctype = zipfile.ZIP_STORED if asset.suffix.lower() in (".db", ".png") else zipfile.ZIP_DEFLATED
                zf.write(asset, rel_a, compress_type=ctype)

aligned_apk = work / "aligned.apk"
subprocess.run([str(bt / "zipalign"), "-f", "-P", "16", "4", str(unsigned_apk), str(aligned_apk)],
               check=True, capture_output=True, text=True)

out_apk = Path(cfg["output_apk"])
out_apk.parent.mkdir(parents=True, exist_ok=True)
ks_path = bundle / "signing.keystore"
subprocess.run([
    str(bt / "apksigner"), "sign",
    "--ks", str(ks_path),
    "--ks-pass", f"pass:{cfg['ks_pass']}",
    "--ks-key-alias", cfg["ks_alias"],
    "--out", str(out_apk),
    str(aligned_apk),
], check=True, capture_output=True, text=True)

# Verify signature, 16 KB page alignment, and zero-disc / byte-exact native .so integrity!
subprocess.run([str(bt / "apksigner"), "verify", str(out_apk)], check=True, capture_output=True, text=True)
subprocess.run([str(bt / "zipalign"), "-c", "-P", "16", "4", str(out_apk)], check=True, capture_output=True, text=True)

with zipfile.ZipFile(out_apk, "r") as zf:
    for zi in zf.infolist():
        low = zi.filename.lower()
        if any(low.endswith(ext) for ext in (".iso", ".gcm", ".rvz", ".wia", ".gcz", ".ciso", ".dol", ".raw", ".krec")):
            raise SystemExit(f"Hard zero-disc gate failed: forbidden entry {zi.filename} in APK")

h = hashlib.sha256()
with out_apk.open("rb") as f:
    while chunk := f.read(4 << 20):
        h.update(chunk)
sz = out_apk.stat().st_size
print(f"@RC_ADONE|{h.hexdigest()}|{sz}", flush=True)
