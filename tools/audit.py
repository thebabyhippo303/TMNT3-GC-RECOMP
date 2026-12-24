# SPDX-License-Identifier: GPL-3.0-only
"""License, secret and game-data scanner for a source tree that is about to become public.

    python3 distro_audit.py FOLDER [--json]

Standard library only and no project imports, so the same file also ships inside every generated repository.
Nothing about any person, computer, game or project is written into this file: the current user name, home
folder, computer name and git email are read while it runs, and callers can pass more.

License rules follow the REUSE convention: a file states its license in an SPDX-License-Identifier line, in a
FILE.license beside it, or in REUSE.toml, and the text of every license used is in LICENSES/.
"""
from __future__ import annotations

import fnmatch
import getpass
import hashlib
import ipaddress
import json
import math
import re
import socket
import subprocess
import sys
import tomllib
from collections.abc import Iterable
from dataclasses import dataclass, field
from pathlib import Path

ALLOW_MARK = "audit-allow:"          # "audit-allow: RULE reason" on a line accepts that one rule on that one line
SKIP_DIRS = frozenset({".git", "__pycache__"})
MAX_SOURCE_BYTES = 8 << 20

# Licenses whose code may be combined into a GPL-3.0-only work, plus the font and documentation licenses that may
# travel beside it.
COMPATIBLE = frozenset({
    "GPL-3.0-only", "GPL-3.0-or-later", "GPL-2.0-or-later", "AGPL-3.0-only", "AGPL-3.0-or-later",
    "LGPL-2.1-only", "LGPL-2.1-or-later", "LGPL-3.0-only", "LGPL-3.0-or-later",
    "MIT", "MIT-0", "X11", "ISC", "0BSD", "BSD-2-Clause", "BSD-3-Clause", "Zlib", "libpng-2.0", "BSL-1.0",
    "Apache-2.0", "MPL-2.0", "Unlicense", "CC0-1.0", "PSF-2.0", "FTL", "bzip2-1.0.6", "LZMA-SDK-9.22", "OFL-1.1", "CC-BY-4.0", "CC-BY-SA-4.0",
    "LicenseRef-UnRAR",
})
_LICENSE_NAMES = re.compile(r"(?i)^(licen[sc]e|copying|notice|unlicense|ofl)([.\-_].*)?$")
_SPDX = re.compile(r"SPDX-License-" r"Identifier:\s*([^\r\n*]+?)\s*(?:\*/|-->|$)", re.M)
_CLOSED = re.compile(
    r"(?i)\b(proprietary and " r"confidential|confidential and " r"proprietary|not for (?:public )?(?:re)?distribution|"
    r"internal use " r"only|in-house use " r"only|unauthori[sz]ed (?:copying|reproduction|distribution))\b")
_NONFREE = re.compile(r"(?i)\b(CC[- ]BY[- ]NC|non-?commercial use " r"only|SS" r"PL|Commons " r"Clause|Business Source " r"License)\b")

_SECRETS: tuple[tuple[str, str, re.Pattern[str]], ...] = (
    ("private-key", "a private key", re.compile(r"-----BEGIN [A-Z0-9 ]*PRIVATE " r"KEY(?: BLOCK)?-----")),
    ("github-token", "a GitHub token", re.compile(r"\b(?:gh[pousr]_[A-Za-z0-9]{30,}|github_pat_[A-Za-z0-9_]{40,})")),
    ("gitlab-token", "a GitLab token", re.compile(r"\bglpat-[A-Za-z0-9_\-]{20,}")),
    ("aws-key", "an AWS key", re.compile(r"\b(?:AKIA|ASIA)[0-9A-Z]{16}\b")),
    ("google-key", "a Google API key", re.compile(r"\bAIza[0-9A-Za-z_\-]{35}\b")),
    ("slack-token", "a Slack token", re.compile(r"\bxox[abeoprs]-[A-Za-z0-9\-]{16,}")),
    ("stripe-key", "a Stripe key", re.compile(r"\b[rs]k_(?:live|test)_[A-Za-z0-9]{16,}")),
    ("ai-service-key", "an AI service key", re.compile(r"\b(?:sk-[A-Za-z0-9_\-]{24,}|hf_[A-Za-z0-9]{30,}|xai-[A-Za-z0-9]{40,})")),
    ("package-token", "a package registry token",
     re.compile(r"\b(?:npm_[A-Za-z0-9]{36}|pypi-[A-Za-z0-9_\-]{50,}|dop_v1_[a-f0-9]{40,})")),
    ("chat-webhook", "a chat webhook address",
     re.compile(r"https://(?:hooks\.slack\.com/services|(?:canary\.|ptb\.)?discord(?:app)?\.com/api/webhooks)/[\w/\-]{20,}")),
    ("signed-token", "a signed web token", re.compile(r"\beyJ[A-Za-z0-9_\-]{10,}\.eyJ[A-Za-z0-9_\-]{10,}\.[A-Za-z0-9_\-]{10,}")),
    ("url-password", "a password inside a web address", re.compile(r"\b[a-z][a-z0-9+.\-]*://[^\s/:@'\"<>{}$]+:([^\s/@'\"<>{}$]{3,})@")),
    ("bearer-token", "an authorization header", re.compile(r"(?i)\bauthorization['\"]?\s*[:=]\s*['\"]?(?:bearer|basic|token)\s+([A-Za-z0-9+/_\-.=]{16,})")),
)
_ASSIGN = re.compile(
    r"(?i)(?<![A-Za-z0-9])([A-Za-z0-9_\-]*(?:api[_-]?key|secret|token|passwd|password|passphrase|storepass|keypass|private[_-]?key)"
    r"[A-Za-z0-9_\-]*)['\"]?\s*(?::=|=>|[:=])\s*(['\"])([^'\"\r\n]{8,})\2")
# The same without quotes, as scripts and settings files write it. Only looked for in those files: in program code an
# unquoted value is a variable.
_BARE = re.compile(
    r"(?i)^\s*(?:-\s+)?(?:export\s+|set\s+|env\s+)?([A-Za-z0-9_.\-]*(?:api[_-]?key|secret|token|passwd|password|passphrase|storepass|keypass|"
    r"private[_-]?key)[A-Za-z0-9_.\-]*)\s*[:=]\s*([^\s'\"#;]{8,})\s*(?:[#;].*)?$")
_BARE_EXTS = frozenset({"", ".sh", ".bash", ".zsh", ".env", ".yml", ".yaml", ".ini", ".cfg", ".conf", ".properties", ".bat", ".cmd", ".txt", ".md"})
_PLACEHOLDER = re.compile(r"(?i)[${}<>%\s]|example|placeholder|change[_-]?me|your[_-]|xxxx|\*{3}|^(?:pass|env|file):")
_SECRET_FILE = re.compile(
    r"(?i)(?:\.(?:keystore|jks|p12|pfx|pem|key|ppk|kdbx)|(?:^|/)(?:id_(?:rsa|dsa|ecdsa|ed25519)|\.env(?:\.[\w\-]+)?|"
    r"\.netrc|\.pypirc|\.npmrc|\.git-credentials|credentials(?:\.json)?|rclone\.conf|local\.properties))$")
_KEYSTORE_MAGIC = b"\xfe\xed\xfe\xed"

_EMAIL = re.compile(r"(?<![\w.+\-/])[A-Za-z0-9][\w.+\-]*@(?:[A-Za-z0-9\-]+\.)+[A-Za-z]{2,}\b")
_EMAIL_OK = re.compile(r"(?i)@(?:[\w\-]+\.)*(?:example\.(?:com|org|net)|users\.noreply\.github\.com|invalid|localhost)$|^(?:git|noreply|no-reply)@")
_HOME = re.compile(r"(?:/home/|/Users/|[A-Za-z]:\\{1,2}Users\\{1,2})([A-Za-z0-9][\w.\-]*)")
_HOME_OK = frozenset({"user", "username", "you", "name", "me", "runner", "public", "default", "shared", "build", "builder", "example"})
_IP = re.compile(r"(?<![\w.])(?:\d{1,3}\.){3}\d{1,3}(?![\w.]|/\d)")          # one address, not a range such as 10.0.0.0/8
_PRIVATE_NETS = tuple(ipaddress.ip_network(n) for n in ("10.0.0.0/8", "172.16.0.0/12", "192.168.0.0/16", "100.64.0.0/10"))

GAME_EXTS = frozenset({
    ".iso", ".gcm", ".rvz", ".wia", ".gcz", ".ciso", ".cso", ".wbfs", ".chd", ".nrg", ".cue", ".dol", ".rel", ".elf", ".raw",
    ".gci", ".sav", ".mcd", ".gcs", ".state", ".krec", ".gba", ".n64", ".z64", ".xex", ".pbp", ".profraw", ".profdata",
    ".tpl", ".thp", ".bnr", ".adp", ".dsp", ".dtm",
})
_BINARY_MAGIC: tuple[tuple[bytes, str], ...] = (
    (b"\x7fELF", "a compiled Linux or Android file"), (b"MZ", "a compiled Windows file"), (b"dex\n", "compiled Android code"),
    (b"\xca\xfe\xba\xbe", "a compiled file"), (b"\xcf\xfa\xed\xfe", "a compiled macOS file"), (b"!<arch>\n", "a compiled library"),
    (b"\0asm", "compiled WebAssembly"), (b"PK\x03\x04", "an archive"), (b"7z\xbc\xaf\x27\x1c", "an archive"),
    (b"\x1f\x8b", "an archive"), (b"\x28\xb5\x2f\xfd", "an archive"), (b"\xfd7zXZ\0", "an archive"), (b"Rar!", "an archive"),
    (b"SQLite format 3\0", "a database"), (b"RVZ\x01", "a disc image"), (b"WIA\x01", "a disc image"), (b"CISO", "a disc image"),
)
_IMAGE_MAGIC = (b"\x89PNG\r\n\x1a\n", b"\xff\xd8\xff", b"GIF8", b"BM", b"\0\0\x01\0", b"DDS ", b"qoif")
_LIFTED = re.compile(r"\b(?:[a-z]\w*_)?(?:func|sub|fn|lbl)_[0-9A-Fa-f]{8}\b")
_CODE_EXTS = frozenset({".c", ".h", ".cc", ".cpp", ".cxx", ".hpp", ".inc", ".s", ".asm", ".ll", ".rs"})
LIFTED_LIMIT = 24                     # a hand-written file names a few guest functions; generated code names hundreds


@dataclass(frozen=True)
class Finding:
    path: str
    line: int                         # 0 when the finding is about the whole file
    kind: str                         # "secret" | "personal" | "license" | "game"
    rule: str
    message: str

    def __str__(self) -> str:
        return f"{self.path}{f':{self.line}' if self.line else ''}: {self.message} [{self.rule}]"


@dataclass
class Report:
    files: int = 0
    licenses: dict[str, str] = field(default_factory=dict)      # path -> SPDX expression
    findings: list[Finding] = field(default_factory=list)
    allowed: list[Finding] = field(default_factory=list)        # accepted by an audit-allow line

    @property
    def ok(self) -> bool:
        return not self.findings

    def summary(self) -> str:
        used = sorted({i for e in self.licenses.values() for i in license_ids(e)})
        if self.ok:
            return f"{self.files} files checked: licenses, secrets and game data are clean ({', '.join(used)})"
        n = len(self.findings)
        return f"{n} problem{'s' if n != 1 else ''} in {len({f.path for f in self.findings})} of {self.files} files"

    def to_dict(self) -> dict:
        return {"ok": self.ok, "files": self.files, "licenses": self.licenses,
                "findings": [vars(f) for f in self.findings], "allowed": [vars(f) for f in self.allowed]}


def mask(text: str) -> str:
    """Enough of a secret to find it, never enough to use it."""
    return f"{text[:3]}… ({len(text)} characters)" if len(text) > 8 else "…"


def license_ids(expr: str) -> list[str]:
    return [t for t in re.split(r"[\s()]+", re.sub(r"\bWITH\s+\S+", "", expr)) if t and t not in ("AND", "OR")]


def license_ok(expr: str) -> bool:
    """True when at least one side of every OR, and all sides of every AND, is compatible."""
    expr = re.sub(r"\bWITH\s+\S+", "", expr).replace("(", " ").replace(")", " ")
    return bool(expr.strip()) and any(
        all(part.strip() in COMPATIBLE for part in re.split(r"\bAND\b", side)) for side in re.split(r"\bOR\b", expr))


def _entropy(text: str) -> float:
    n = len(text)
    return -sum(c / n * math.log2(c / n) for c in (text.count(ch) for ch in set(text)))


def local_identities() -> dict[str, str]:
    """What this computer would give away: {text to look for: what it is}. Read at run time, never stored."""
    out: dict[str, str] = {}
    try:
        out[str(Path.home())] = "your home folder"
    except RuntimeError:
        pass
    try:
        user = getpass.getuser()
        if len(user) >= 3 and user.lower() not in _HOME_OK | {"root", "admin"}:
            out[f"{user}@"] = "your user name on a computer"
    except (KeyError, OSError):
        pass
    host = socket.gethostname().split(".")[0]
    if len(host) >= 5 and re.search(r"[\d\-]", host) and not host.lower().startswith("localhost"):
        out[host] = "this computer's name"
    try:
        r = subprocess.run(["git", "config", "--get", "user.email"], capture_output=True, text=True, timeout=5)
        if "@" in r.stdout:
            out[r.stdout.strip()] = "your email address"
    except (OSError, subprocess.SubprocessError):
        pass
    return out


def _load_reuse(root: Path, findings: list[Finding]) -> list[tuple[list[str], str, str]]:
    p = root / "REUSE.toml"
    if not p.is_file():
        return []
    try:
        rows = tomllib.loads(p.read_text(encoding="utf-8")).get("annotations", [])
        out = []
        for row in rows:
            paths = row.get("path", [])
            out.append(([paths] if isinstance(paths, str) else list(paths), str(row.get("SPDX-License-" "Identifier", "")), str(row.get("SPDX-FileCopyrightText", ""))))
        return out
    except (OSError, ValueError, AttributeError) as e:
        findings.append(Finding("REUSE.toml", 0, "license", "reuse-file", f"REUSE.toml can't be read: {e}"))
        return []


def _file_license(p: Path, rel: str, text: str | None, rows: list[tuple[list[str], str, str]]) -> str:
    side = p.with_name(p.name + ".license")
    if side.is_file() and (m := _SPDX.search(side.read_text(encoding="utf-8", errors="replace"))):
        return m.group(1).strip()
    if text is not None and (m := _SPDX.search(text[:4096])):
        return m.group(1).strip()
    found = ""
    for pats, expr, _ in rows:        # the last matching row wins, as in REUSE
        if any(fnmatch.fnmatchcase(rel, q) for q in pats):
            found = expr
    return found


def _decode(raw: bytes) -> str | None:
    """The text of a file, or None for a binary file. UTF-16 text is full of zero bytes but is still text."""
    if raw.startswith((b"\xff\xfe", b"\xfe\xff")):
        return raw.decode("utf-16", errors="replace")
    head = raw[:8192]
    if b"\0" not in head:
        return raw.decode("utf-8", errors="replace")
    for first, codec in ((1, "utf-16-le"), (0, "utf-16-be")):
        if len(head) >= 16 and head[first::2].count(0) > 0.8 * len(head[first::2]) and head[1 - first::2].count(0) < 0.1 * len(head) / 2:
            return raw.decode(codec, errors="replace")
    return None


def _pieces(text: str, size: int = 16000, overlap: int = 1000) -> Iterable[tuple[int, str, str]]:
    """(line number, piece, whole line): very long lines come in overlapping pieces, so nothing in them is skipped."""
    for no, line in enumerate(text.splitlines(), 1):
        if len(line) <= size:
            yield no, line, line
            continue
        for a in range(0, len(line), size - overlap):
            yield no, line[a:a + size], line


def _scan_binary(rel: str, raw: bytes, identities: dict[str, str]) -> Iterable[Finding]:
    """Secrets and private names can sit in a binary file too."""
    text = raw.decode("latin-1")
    for rule, what, rx in _SECRETS:
        for m in rx.finditer(text):
            if not (m.lastindex and _PLACEHOLDER.search(m.group(m.lastindex))):
                yield Finding(rel, 0, "secret", rule, f"has what looks like {what} inside: {mask(m.group(m.lastindex or 0))}")
    for needle, what in identities.items():
        if needle.encode() in raw:
            yield Finding(rel, 0, "personal", "identity", f"contains {what}")


def _scan_text(rel: str, text: str, is_license_text: bool, identities: dict[str, str]) -> Iterable[tuple[Finding, str]]:
    seen: set[Finding] = set()
    for f, line in _scan_pieces(rel, text, is_license_text, identities):
        if f not in seen:               # the overlap of two pieces of one long line reports things twice
            seen.add(f)
            yield f, line


def _scan_pieces(rel: str, text: str, is_license_text: bool, identities: dict[str, str]) -> Iterable[tuple[Finding, str]]:
    bare = Path(rel).suffix.lower() in _BARE_EXTS and not is_license_text
    for no, line, whole in _pieces(text):
        taken = False
        for rule, what, rx in _SECRETS:
            for m in rx.finditer(line):
                val = m.group(m.lastindex or 0)
                if m.lastindex and _PLACEHOLDER.search(val):
                    continue
                taken = True
                yield Finding(rel, no, "secret", rule, f"looks like {what}: {mask(val)}"), whole
        if not taken:
            for m in _ASSIGN.finditer(line):
                val = m.group(3)
                if _PLACEHOLDER.search(val) or re.fullmatch(r"[A-Za-z_.\-/]+", val) or _entropy(val) < 2.8:
                    continue
                yield Finding(rel, no, "secret", "written-secret", f"{m.group(1)} has its value written in the file: {mask(val)}"), whole
                taken = True
        if bare and not taken and (m := _BARE.match(line)):
            val = m.group(2)
            if not _PLACEHOLDER.search(val) and re.search(r"\d", val) and re.search(r"[A-Za-z]", val) and _entropy(val) >= 2.8 and "(" not in val:
                yield Finding(rel, no, "secret", "written-secret", f"{m.group(1)} has its value written in the file: {mask(val)}"), whole
        for needle, what in identities.items():
            if needle in line:
                yield Finding(rel, no, "personal", "identity", f"contains {what}"), whole
        for m in _HOME.finditer(line):
            if m.group(1).lower() not in _HOME_OK:
                yield Finding(rel, no, "personal", "home-folder", "contains somebody's home folder path"), whole
        if not is_license_text and "copyright" not in line.lower():
            for m in _EMAIL.finditer(line):
                if not _EMAIL_OK.search(m.group(0)):
                    yield Finding(rel, no, "personal", "email", f"contains an email address: {mask(m.group(0))}"), whole
        for m in _IP.finditer(line):
            try:
                ip = ipaddress.ip_address(m.group(0))
            except ValueError:
                continue
            if any(ip in net for net in _PRIVATE_NETS):
                yield Finding(rel, no, "personal", "private-address", "contains a private network address"), whole
        if not is_license_text and (m := _CLOSED.search(line)):
            yield Finding(rel, no, "license", "closed-notice", f"says \"{m.group(0)}\", which contradicts an open license"), whole
        if not is_license_text and (m := _NONFREE.search(line)):
            yield Finding(rel, no, "license", "nonfree-terms", f"mentions terms that aren't allowed here: {m.group(0)}"), whole


def audit_tree(root: Path, *, known_art: Iterable[str] = (), identities: dict[str, str] | None = None,
               skip_dirs: Iterable[str] = (), only: Iterable[str] | None = None) -> Report:
    """Scan every file under root.

    known_art   SHA-256 of pictures whose origin the caller knows, for example ones it drew itself.
    identities  more private text to look for, added to local_identities().
    skip_dirs   top-level folders to leave out, for example a build output folder.
    only        limit the per-file scan to these relative paths.
    """
    rep = Report()
    art = set(known_art)
    who = {**local_identities(), **{k: v for k, v in (identities or {}).items() if len(k) >= 4}}
    skip = set(skip_dirs)
    wanted = None if only is None else set(only)
    rows = _load_reuse(root, rep.findings)
    ours = next((who for pats, _, who in rows if "**" in pats), "")
    texts = {p.stem for p in (root / "LICENSES").glob("*") if p.is_file()} if (root / "LICENSES").is_dir() else set()

    for p in sorted(root.rglob("*")):
        relp = p.relative_to(root)
        rel = relp.as_posix()
        if relp.parts[0] in skip or SKIP_DIRS.intersection(relp.parts) or (wanted is not None and rel not in wanted):
            continue
        if p.is_symlink():
            rep.findings.append(Finding(rel, 0, "personal", "link", "is a link to somewhere else, not a file"))
            continue
        if not p.is_file():
            continue
        rep.files += 1
        raw = p.read_bytes()
        add = rep.findings.append
        if _SECRET_FILE.search(rel) or raw[:4] == _KEYSTORE_MAGIC:
            add(Finding(rel, 0, "secret", "secret-file", "is a kind of file that holds keys or passwords"))
        if p.suffix.lower() in GAME_EXTS or (len(raw) > 0x20 and raw[0x1C:0x20] == b"\xc2\x33\x9f\x3d"):
            add(Finding(rel, 0, "game", "game-file", "is game data, a save, or something recorded from the game"))
        elif what := next((w for magic, w in _BINARY_MAGIC if raw.startswith(magic)), ""):
            add(Finding(rel, 0, "game", "binary", f"is {what}, not source"))
        elif raw.startswith(_IMAGE_MAGIC) and hashlib.sha256(raw).hexdigest() not in art:
            add(Finding(rel, 0, "game", "unknown-art", "is a picture whose origin isn't known, so it could be game art"))
        if len(raw) > MAX_SOURCE_BYTES:
            add(Finding(rel, 0, "game", "too-big", f"is {len(raw) >> 20} MB, too big for a source file"))
            continue

        text = _decode(raw)
        is_license_text = relp.parts[0] == "LICENSES" or bool(_LICENSE_NAMES.match(p.name))
        if text is not None:
            others = any(by != ours and any(fnmatch.fnmatchcase(rel, q) for q in pats) for pats, _, by in rows)
            for f, line in _scan_text(rel, text, is_license_text, who):
                if others and f.rule in ("email", "closed-notice"):     # somebody else's published code: signed by its author, under its own license
                    continue
                (rep.allowed if f"{ALLOW_MARK} {f.rule}" in line else rep.findings).append(f)
            if p.suffix.lower() in _CODE_EXTS and len(_LIFTED.findall(text)) >= LIFTED_LIMIT:
                add(Finding(rel, 0, "game", "lifted-code", "is code generated from the game"))

        else:
            rep.findings.extend(_scan_binary(rel, raw, who))
            if not any(f.path == rel and f.kind == "game" for f in rep.findings) and hashlib.sha256(raw).hexdigest() not in art:
                add(Finding(rel, 0, "game", "unknown-binary", "is a binary file whose origin isn't known"))

        if is_license_text or p.suffix == ".license":
            continue
        expr = _file_license(p, rel, text, rows)
        if not expr:
            add(Finding(rel, 0, "license", "no-license", "doesn't say what license it's under"))
            continue
        rep.licenses[rel] = expr
        if not license_ok(expr):
            add(Finding(rel, 0, "license", "incompatible", f"is under {expr}, which can't be combined with GPL-3.0"))
        ids = license_ids(expr)
        have = [i in texts for i in ids]
        if ids and not (any(have) if " OR " in expr else all(have)):
            missing = ", ".join(i for i, h in zip(ids, have) if not h)
            add(Finding(rel, 0, "license", "missing-text", f"is under {expr}, but LICENSES/ has no text for {missing}"))

    if wanted is None and not any(_LICENSE_NAMES.match(q.name) for q in root.iterdir() if q.is_file()):
        rep.findings.append(Finding("LICENSE", 0, "license", "no-license-file", "the top folder has no LICENSE file"))
    return rep


def main(argv: list[str] | None = None) -> int:
    import argparse
    ap = argparse.ArgumentParser(description="Check a source folder for license problems, secrets and game data.")
    ap.add_argument("folder", type=Path)
    ap.add_argument("--skip", action="append", default=[], metavar="DIR", help="leave out a top-level folder")
    ap.add_argument("--art", type=Path, help="JSON list of SHA-256 values of pictures that are known to be fine")
    ap.add_argument("--json", action="store_true", help="print the full report as JSON")
    a = ap.parse_args(argv)
    art = json.loads(a.art.read_text(encoding="utf-8")) if a.art else []
    rep = audit_tree(a.folder.resolve(), known_art=art, skip_dirs=a.skip)
    if a.json:
        print(json.dumps(rep.to_dict(), indent=2))
    else:
        for f in rep.findings:
            print(f)
        print(rep.summary())
    return 0 if rep.ok else 1


if __name__ == "__main__":
    sys.exit(main())
