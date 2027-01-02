#!/usr/bin/env python3
"""The dependency authority PLT-200 evidence is checked against.

A `dependencyClosure` block inside an evidence record is attacker-influenced
text.  On its own it proves nothing: a record can name any library at any
version and a validator that only checks the *shape* of those strings will
certify a fabricated list.  This module supplies the missing half -- an
external list of what SparkEngine is actually allowed to depend on.

Two sources feed it, and neither is the evidence record:

  1. `ThirdParty/dependencies.lock` -- the manifest CMake already consumes at
     configure time.  It is the repository's real answer to "what third-party
     code is vendored here", and it is enforced today by the
     `check-thirdparty-manifest` CI job.  Submodule pins in it are CMake
     variables resolved from the repository gitlinks, so the authority records
     the exact 40-hex revision the tree holds.
  2. A curated `platformRuntime` block for the operating-system and
     redistributable libraries a Windows install pulls in, which cannot come
     from a source manifest.  These are committed and reviewed, and an
     evidence record still has to produce the real bytes of each one.

The generated authority is committed to
`docs/certification/dependency-authority.json`.  `--check` re-derives it and
fails on any drift, so a submodule bump or a manifest edit forces the closure
to be re-certified instead of silently inheriting the old verdict.

The validator only ever *reads* the committed authority and confirms its
recorded digest still matches the LF-normalized manifest bytes.  It never shells out to git,
so validation stays deterministic and hermetic; the git-backed drift gate is
this module's `--check` mode, wired into CI and CTest.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import re
import subprocess
import sys
from pathlib import Path
from typing import Any, Callable

TOOLS_DIR = Path(__file__).resolve().parent
REPO_ROOT = TOOLS_DIR.parents[1]

LOCK_RELPATH = "ThirdParty/dependencies.lock"
AUTHORITY_RELPATH = "docs/certification/dependency-authority.json"

AUTHORITY_SCHEMA_VERSION = 1

# The manifest is a CMake file; it is small and must stay small.
MAX_LOCK_BYTES = 512 * 1024
MAX_AUTHORITY_BYTES = 512 * 1024

MAX_THIRD_PARTY_ENTRIES = 200
MAX_PLATFORM_ENTRIES = 200

_LOCK_FIELDS = (
    "name",
    "sourceUrl",
    "version",
    "license",
    "localPath",
    "requiredFiles",
    "featureMacro",
    "fallback",
    "severity",
    "licenseNotices",
)

_GITLINK_CALL_RE = re.compile(
    r'_spark_manifest_gitlink_revision\(\s*"([^"\n]+)"\s+(_[A-Za-z0-9_]+)\s*\)'
)
_ENTRY_LINE_RE = re.compile(r'^\s*"(.*)"\s*$')
_VARIABLE_RE = re.compile(r"\$\{([A-Za-z0-9_]+)\}")
_GITLINK_RECORD_RE = re.compile(r"^160000 commit ([0-9a-f]{40})\s")
_SHA1_RE = re.compile(r"\A[0-9a-f]{40}\Z")
# A manifest version that pins a single tracked file: "(<file> blob <40-hex>)".
_BLOB_CLAIM_RE = re.compile(r"\(([^()\s]+) blob ([0-9a-f]{40})\)")
_BLOB_RECORD_RE = re.compile(r"^100(?:644|755) blob ([0-9a-f]{40})\t")

_SET_OPEN = "set(SPARK_THIRDPARTY_AUDIT_ENTRIES"

# Reviewed Windows image names of vendored libraries that ship as their own
# DLL in the application directory, keyed by manifest name.  A package-local
# DLL can only be tied to a closure identity through this table: the import
# graph measures file names ("sdl2.dll"), the manifest names projects
# ("SDL2").  It is empty because every vendored library is linked statically
# into the Windows binaries today (SDL2 is only built off Windows), so a
# third-party DLL in a Windows package is refused until it is reviewed here.
THIRD_PARTY_PACKAGE_IMAGES: dict[str, tuple[str, ...]] = {}


class AuthorityError(Exception):
    """The dependency authority cannot be derived or is inconsistent."""


# ── Manifest parsing ───────────────────────────────────────────────────────


def parse_lock(text: str) -> tuple[list[dict[str, str]], dict[str, str]]:
    """Parse the audit-entry block and the gitlink variable declarations.

    Returns (entries, gitlink_vars) where gitlink_vars maps a CMake variable
    name to the repository-relative submodule path whose gitlink fills it.
    """
    gitlink_vars: dict[str, str] = {}
    for path, var in _GITLINK_CALL_RE.findall(text):
        if var in gitlink_vars and gitlink_vars[var] != path:
            raise AuthorityError(f"gitlink variable {var!r} declared twice")
        gitlink_vars[var] = path

    lines = text.splitlines()
    starts = [i for i, line in enumerate(lines) if line.strip().startswith(_SET_OPEN)]
    if len(starts) != 1:
        raise AuthorityError(
            f"expected exactly one {_SET_OPEN}...) block, found {len(starts)}"
        )

    entries: list[dict[str, str]] = []
    closed = False
    for line in lines[starts[0] + 1 :]:
        stripped = line.strip()
        if stripped == ")":
            closed = True
            break
        if not stripped:
            continue
        match = _ENTRY_LINE_RE.match(line)
        if match is None:
            raise AuthorityError(f"unparsable manifest entry line: {line.strip()!r}")
        entries.append(_split_entry(match.group(1)))
    if not closed:
        raise AuthorityError("manifest audit-entry block is not terminated by ')'")
    if not entries:
        raise AuthorityError("manifest audit-entry block is empty")
    if len(entries) > MAX_THIRD_PARTY_ENTRIES:
        raise AuthorityError(
            f"manifest declares {len(entries)} entries (max {MAX_THIRD_PARTY_ENTRIES})"
        )
    return entries, gitlink_vars


def _split_entry(raw: str) -> dict[str, str]:
    parts = raw.split("|")
    if len(parts) != len(_LOCK_FIELDS):
        raise AuthorityError(
            f"manifest entry has {len(parts)} fields, expected "
            f"{len(_LOCK_FIELDS)}: {raw[:120]!r}"
        )
    entry = dict(zip(_LOCK_FIELDS, parts))
    for field, value in entry.items():
        if not value.strip():
            raise AuthorityError(f"manifest entry field {field!r} is blank: {raw[:120]!r}")
    if entry["severity"] not in ("ERROR", "WARN"):
        raise AuthorityError(
            f"manifest entry {entry['name']!r} has severity {entry['severity']!r}"
        )
    return entry


def resolve_gitlinks(repo_root: Path, gitlink_vars: dict[str, str]) -> dict[str, str]:
    """Read the exact 40-hex revision each submodule gitlink holds in HEAD."""
    resolved: dict[str, str] = {}
    for var, submodule_path in sorted(gitlink_vars.items()):
        try:
            completed = subprocess.run(
                ["git", "ls-tree", "HEAD", "--", submodule_path],
                cwd=str(repo_root),
                capture_output=True,
                text=True,
                check=False,
            )
        except OSError as exc:  # pragma: no cover - git absent
            raise AuthorityError(f"cannot run git to resolve {submodule_path!r}: {exc}") from exc
        if completed.returncode != 0:
            raise AuthorityError(
                f"git ls-tree failed for {submodule_path!r}: "
                f"{completed.stderr.strip()[:200]}"
            )
        record = completed.stdout.strip()
        match = _GITLINK_RECORD_RE.match(record)
        if match is None:
            raise AuthorityError(
                f"{submodule_path!r} is not a mode-160000 gitlink in HEAD: {record[:120]!r}"
            )
        resolved[var] = match.group(1)
    return resolved


def substitute(value: str, resolved: dict[str, str]) -> str:
    """Replace ${var} references, refusing any that cannot be resolved."""

    def _one(match: re.Match[str]) -> str:
        name = match.group(1)
        if name not in resolved:
            raise AuthorityError(f"unresolved manifest variable ${{{name}}}")
        return resolved[name]

    out = _VARIABLE_RE.sub(_one, value)
    if _VARIABLE_RE.search(out):  # pragma: no cover - defensive
        raise AuthorityError(f"variable substitution left a reference in {out!r}")
    return out


# ── Authority construction ─────────────────────────────────────────────────


def _canonical_manifest_bytes(raw: bytes) -> bytes:
    """Keep the manifest digest stable across Windows CRLF and POSIX LF checkouts."""
    return raw.replace(b"\r\n", b"\n")


def manifest_digest(raw: bytes) -> str:
    """Return the platform-stable digest used by the committed authority."""
    return hashlib.sha256(_canonical_manifest_bytes(raw)).hexdigest()


def sha256_file(path: Path) -> str:
    raw = path.read_bytes()
    if len(raw) > MAX_LOCK_BYTES:
        raise AuthorityError(f"{path.name}: {len(raw)} bytes exceeds {MAX_LOCK_BYTES}")
    return manifest_digest(raw)


def head_blob_lookup(repo_root: Path) -> Callable[[str], str | None]:
    """Return a lookup of the blob id HEAD records for a repository-relative file."""

    def _lookup(relative: str) -> str | None:
        try:
            completed = subprocess.run(
                ["git", "ls-tree", "HEAD", "--", relative],
                cwd=str(repo_root),
                capture_output=True,
                text=True,
                check=False,
            )
        except OSError as exc:  # pragma: no cover - git absent
            raise AuthorityError(f"cannot run git to resolve {relative!r}: {exc}") from exc
        if completed.returncode != 0:
            raise AuthorityError(
                f"git ls-tree failed for {relative!r}: {completed.stderr.strip()[:200]}"
            )
        match = _BLOB_RECORD_RE.match(completed.stdout.strip())
        return match.group(1) if match else None

    return _lookup


def verify_blob_claims(
    entries: list[dict[str, str]], lookup: Callable[[str], str | None]
) -> int:
    """Refuse a manifest version that names a file blob HEAD does not hold.

    A version such as ``snapshot (stb_image.h blob <40-hex>)`` is an identity
    claim about a tracked file under the entry's local path.  When that file
    is rewritten the claim goes stale silently, and every record derived from
    the manifest (this authority, THIRD_PARTY_NOTICES) then ships a blob that
    no longer exists at that path.  Returns the number of claims verified.
    """
    verified = 0
    for entry in entries:
        claims = _BLOB_CLAIM_RE.findall(entry["version"])
        for file_name, claimed in claims:
            if "/" in file_name or "\\" in file_name or file_name in (".", ".."):
                raise AuthorityError(
                    f"manifest entry {entry['name']!r} names blob file {file_name!r}; "
                    "use a bare file name under the entry's local path"
                )
            relative = f"{entry['localPath'].strip().rstrip('/')}/{file_name}"
            actual = lookup(relative)
            if actual is None:
                raise AuthorityError(
                    f"manifest entry {entry['name']!r} claims blob {claimed} for "
                    f"{relative!r}, but HEAD tracks no such file"
                )
            if actual != claimed:
                raise AuthorityError(
                    f"manifest entry {entry['name']!r} claims blob {claimed} for "
                    f"{relative!r}, but HEAD holds blob {actual}; update the version "
                    f"in {LOCK_RELPATH} and regenerate the derived records"
                )
            verified += 1
    return verified


def build_third_party(repo_root: Path) -> tuple[list[dict[str, Any]], str]:
    """Derive the third-party section of the authority from the manifest."""
    lock_path = repo_root / LOCK_RELPATH
    if not lock_path.is_file():
        raise AuthorityError(f"dependency manifest missing: {LOCK_RELPATH}")
    raw = _canonical_manifest_bytes(lock_path.read_bytes())
    if len(raw) > MAX_LOCK_BYTES:
        raise AuthorityError(f"{LOCK_RELPATH}: {len(raw)} bytes exceeds {MAX_LOCK_BYTES}")
    text = raw.decode("utf-8")

    entries, gitlink_vars = parse_lock(text)
    resolved = resolve_gitlinks(repo_root, gitlink_vars)
    verify_blob_claims(entries, head_blob_lookup(repo_root))

    derived: list[dict[str, Any]] = []
    seen: set[str] = set()
    for entry in entries:
        name = entry["name"].strip()
        key = name.casefold()
        if key in seen:
            raise AuthorityError(f"manifest declares {name!r} twice")
        seen.add(key)
        item: dict[str, Any] = {
            "name": name,
            "version": substitute(entry["version"].strip(), resolved),
            "source": "bundled",
            "localPath": entry["localPath"].strip(),
            "severity": entry["severity"],
            # Vendored third-party code is compiled into the engine
            # binaries, so it is legitimate to *name* in a closure but is
            # never a separate runtime file a row must ship.
            "requiredForRows": [],
        }
        if name in THIRD_PARTY_PACKAGE_IMAGES:
            item["imageNames"] = sorted(THIRD_PARTY_PACKAGE_IMAGES[name])
        derived.append(item)
    stale = sorted(set(THIRD_PARTY_PACKAGE_IMAGES) - {item["name"] for item in derived})
    if stale:
        raise AuthorityError(f"THIRD_PARTY_PACKAGE_IMAGES names no manifest entry: {stale}")
    derived.sort(key=lambda item: item["name"].casefold())
    return derived, manifest_digest(raw)


def default_platform_runtime() -> list[dict[str, Any]]:
    """The operating-system and redistributable libraries a Windows row ships.

    These cannot be derived from a source manifest, so they are committed and
    reviewed here.  Version strings on OS libraries are host-specific, so each
    entry pins a bounded anchored *shape* rather than an exact string; the
    file's real bytes are still measured out of the evidence bundle, so an
    entry that matches the shape but not a real file cannot certify.

    The 'system' entries are the operating-system DLLs the MSVC v143 images
    import, read from their PE import tables with pe_imports.py (a
    windows-release Release bin/ of 2026-09-28, a windows-shipping MinSizeRel
    bin/ of 2026-09-23, and the app-local VC143 CRT the redist component
    installs).  A DLL is required
    for both rows when SparkEngine.exe, the product executable of both rows,
    imports it in both trees; it is authorised but not row-required when
    only the editor or a tool imports it.  SparkEngine.exe statically imports
    d3d11.dll, dxgi.dll and d3dcompiler_47.dll, so the NullRHI row needs them
    on the host too even though it never renders (HEAD-220).
    """
    d3d11_row = "win11-x64-msvc143-d3d11"
    nullrhi_row = "win11-x64-msvc143-nullrhi"
    both_rows = [d3d11_row, nullrhi_row]
    msvc_pattern = r"^14\.[0-9]{1,3}\.[0-9]{1,5}\.[0-9]{1,5}$"
    os_pattern = r"^10\.0\.[0-9]{1,6}\.[0-9]{1,6}$"

    def system(name: str, rows: list[str], justification: str) -> dict[str, Any]:
        return {
            "name": name,
            "versionPattern": os_pattern,
            "source": "system",
            "requiredForRows": list(rows),
            "justification": justification,
        }

    return [
        {
            "name": "msvcp140.dll",
            "versionPattern": msvc_pattern,
            "source": "vcredist",
            "requiredForRows": [d3d11_row, nullrhi_row],
            "justification": "MSVC C++ runtime; every MSVC-built Shipping binary links it.",
        },
        {
            "name": "msvcp140_2.dll",
            "versionPattern": msvc_pattern,
            "source": "vcredist",
            "requiredForRows": [],
            "justification": "MSVC math runtime for three-argument std::hypot imported by SparkRuntime.dll and SparkEditor.exe.",
        },
        {
            "name": "vcruntime140.dll",
            "versionPattern": msvc_pattern,
            "source": "vcredist",
            "requiredForRows": [d3d11_row, nullrhi_row],
            "justification": "MSVC C runtime.",
        },
        {
            "name": "vcruntime140_1.dll",
            "versionPattern": msvc_pattern,
            "source": "vcredist",
            "requiredForRows": [d3d11_row, nullrhi_row],
            "justification": "MSVC x64 exception-handling runtime.",
        },
        system(
            "d3d11.dll",
            both_rows,
            "Direct3D 11 runtime for the primary RHI backend; SparkEngine.exe imports it "
            "statically, so the NullRHI row loads it too.",
        ),
        system(
            "dxgi.dll",
            both_rows,
            "DXGI adapter/swapchain runtime; SparkEngine.exe imports it statically.",
        ),
        system(
            "d3dcompiler_47.dll",
            both_rows,
            "HLSL-to-DXBC compiler (Spark::RHI::CompileShader). No install component ships "
            "it; the loader takes the Windows 10+ in-box copy from System32.",
        ),
        system(
            "d3d12.dll",
            both_rows,
            "Direct3D 12 runtime; SparkEngine.exe imports it statically for the D3D12 backend.",
        ),
        system(
            "xaudio2_9.dll",
            [],
            "XAudio2 backend. The Windows SDK's inline XAudio2Create loads it with "
            "LoadLibraryEx(LOAD_LIBRARY_SEARCH_SYSTEM32), so it is in no image's import "
            "table and a measured PE closure can never contain it; requiring it for a row "
            "would make that row uncertifiable.",
        ),
        system("kernel32.dll", both_rows, "Win32 base API; every image imports it."),
        system("user32.dll", both_rows, "Win32 windowing and input."),
        system("gdi32.dll", both_rows, "Win32 GDI."),
        system("imm32.dll", both_rows, "Win32 Input Method Manager."),
        system("advapi32.dll", both_rows, "Win32 registry and security APIs."),
        system("ole32.dll", both_rows, "COM runtime."),
        system("shell32.dll", both_rows, "Win32 shell API (CommandLineToArgvW)."),
        system("bcrypt.dll", both_rows, "CNG random numbers (BCryptGenRandom)."),
        system("dbghelp.dll", both_rows, "Crash-dump writing and stack symbolisation."),
        system("winmm.dll", both_rows, "Windows multimedia API, linked by SparkEngineLib."),
        system(
            "comdlg32.dll",
            [],
            "Common file dialogs; only SparkEditor.exe imports it.",
        ),
        system(
            "ws2_32.dll",
            [],
            "Winsock; SparkEditor.exe imports it, and SparkEngine.exe does only when "
            "ENABLE_NETWORKING is ON, which windows-shipping turns off.",
        ),
        system(
            "winhttp.dll",
            [],
            "HTTP client; only SparkInstaller.exe and SparkBuild.exe import it.",
        ),
        system(
            "dwmapi.dll",
            [],
            "Desktop Window Manager (dark title bar, window backdrop); only SparkEditor.exe and "
            "SparkLauncher.exe import it.",
        ),
    ]


def build_authority(
    repo_root: Path, *, platform_runtime: list[dict[str, Any]] | None = None
) -> dict[str, Any]:
    third_party, lock_digest = build_third_party(repo_root)
    runtime = (
        default_platform_runtime() if platform_runtime is None else platform_runtime
    )
    if len(runtime) > MAX_PLATFORM_ENTRIES:
        raise AuthorityError(
            f"platformRuntime declares {len(runtime)} entries "
            f"(max {MAX_PLATFORM_ENTRIES})"
        )
    return {
        "schemaVersion": AUTHORITY_SCHEMA_VERSION,
        "generatedFrom": LOCK_RELPATH,
        "sourceSha256": lock_digest,
        "note": (
            "Generated by Tools/platform-cert/dependency_authority.py --generate. "
            "thirdParty is derived from the manifest CMake consumes; platformRuntime "
            "is curated and reviewed. Regenerate after any manifest or submodule "
            "change, then re-collect certification evidence."
        ),
        "thirdParty": third_party,
        "platformRuntime": runtime,
    }


# ── Loading and matching (no git, no subprocess) ───────────────────────────


class Authority:
    """The committed authority, indexed for exact (name, source) lookup."""

    def __init__(self, document: dict[str, Any]) -> None:
        self.document = document
        self.by_identity: dict[tuple[str, str], dict[str, Any]] = {}
        self.required_for_row: dict[str, list[tuple[str, str]]] = {}
        # Package-local DLL file name -> the (name, source) identity it ships.
        self.package_images: dict[str, tuple[str, str]] = {}

        for section in ("thirdParty", "platformRuntime"):
            for entry in document[section]:
                key = (entry["name"].casefold(), entry["source"])
                if key in self.by_identity:
                    raise AuthorityError(
                        f"dependency authority declares {entry['name']!r} "
                        f"from {entry['source']!r} twice"
                    )
                self.by_identity[key] = entry
                for row_id in entry.get("requiredForRows", []):
                    self.required_for_row.setdefault(row_id, []).append(key)

        platform_names = {entry["name"].casefold() for entry in document["platformRuntime"]}
        for entry in document["thirdParty"]:
            for image in entry.get("imageNames", []):
                if image in self.package_images or image in platform_names:
                    raise AuthorityError(
                        f"dependency authority maps image {image!r} to more than one dependency"
                    )
                self.package_images[image] = (entry["name"], entry["source"])

    def names(self) -> set[str]:
        return {name for name, _ in self.by_identity}

    def lookup(self, name: str, source: str) -> dict[str, Any] | None:
        return self.by_identity.get((name.casefold(), source))

    def required_keys(self, row_id: str) -> list[tuple[str, str]]:
        return list(self.required_for_row.get(row_id, []))


def _require(condition: bool, message: str) -> None:
    if not condition:
        raise AuthorityError(message)


def validate_authority_document(document: Any) -> dict[str, Any]:
    """Structurally validate a loaded authority document, fail-closed."""
    _require(isinstance(document, dict), "dependency authority must be an object")
    allowed = {
        "schemaVersion",
        "generatedFrom",
        "sourceSha256",
        "note",
        "thirdParty",
        "platformRuntime",
    }
    extra = sorted(set(document) - allowed)
    _require(not extra, f"dependency authority has unknown fields {extra}")
    for field in ("schemaVersion", "generatedFrom", "sourceSha256", "thirdParty", "platformRuntime"):
        _require(field in document, f"dependency authority is missing {field!r}")
    _require(
        document["schemaVersion"] == AUTHORITY_SCHEMA_VERSION
        and not isinstance(document["schemaVersion"], bool),
        f"dependency authority schemaVersion must be {AUTHORITY_SCHEMA_VERSION}",
    )
    _require(
        document["generatedFrom"] == LOCK_RELPATH,
        f"dependency authority must be generated from {LOCK_RELPATH}",
    )
    _require(
        isinstance(document["sourceSha256"], str)
        and _SHA256_RE.match(document["sourceSha256"]) is not None,
        "dependency authority sourceSha256 must be 64 lowercase hex characters",
    )

    third_party = document["thirdParty"]
    runtime = document["platformRuntime"]
    _require(isinstance(third_party, list), "thirdParty must be a list")
    _require(isinstance(runtime, list), "platformRuntime must be a list")
    _require(
        len(third_party) <= MAX_THIRD_PARTY_ENTRIES,
        f"thirdParty declares more than {MAX_THIRD_PARTY_ENTRIES} entries",
    )
    _require(
        len(runtime) <= MAX_PLATFORM_ENTRIES,
        f"platformRuntime declares more than {MAX_PLATFORM_ENTRIES} entries",
    )

    for index, entry in enumerate(third_party):
        _validate_entry(entry, f"thirdParty[{index}]", exact_version=True)
        if "imageNames" in entry:
            _validate_image_names(entry["imageNames"], f"thirdParty[{index}]")
    for index, entry in enumerate(runtime):
        _validate_entry(entry, f"platformRuntime[{index}]", exact_version=False)
        _require(
            "imageNames" not in entry,
            f"platformRuntime[{index}]: imageNames belongs to thirdParty entries only",
        )
    return document


def _validate_image_names(images: Any, context: str) -> None:
    """A thirdParty entry's package-local DLL names: bare, case-folded file names."""
    _require(
        isinstance(images, list) and 0 < len(images) <= 16,
        f"{context}: imageNames must be a non-empty list of at most 16 names",
    )
    for image in images:
        _require(
            isinstance(image, str) and _IMAGE_NAME_RE.match(image) is not None,
            f"{context}: imageNames entry {image!r} is not a lower-case .dll file name",
        )
        _require(
            not image.startswith(("api-ms-win-", "ext-ms-")),
            f"{context}: imageNames entry {image!r} is an operating-system API set",
        )
    _require(images == sorted(set(images)), f"{context}: imageNames must be sorted and unique")


_SHA256_RE = re.compile(r"\A[0-9a-f]{64}\Z")
_DEP_NAME_RE = re.compile(r"\A[A-Za-z0-9][A-Za-z0-9 ._+/-]{0,259}\Z")
_ROW_ID_RE = re.compile(r"\A[a-z0-9][a-z0-9._-]{0,63}\Z")
_IMAGE_NAME_RE = re.compile(r"\A[a-z0-9_][a-z0-9_.+-]{0,250}\.dll\Z")
VALID_SOURCES = frozenset({"system", "bundled", "vcredist", "directx", "sdk"})


def _validate_entry(entry: Any, context: str, *, exact_version: bool) -> None:
    _require(isinstance(entry, dict), f"{context}: must be an object")
    _require(
        isinstance(entry.get("name"), str)
        and _DEP_NAME_RE.match(entry["name"]) is not None,
        f"{context}: name is missing or malformed",
    )
    _require(
        entry.get("source") in VALID_SOURCES,
        f"{context}: source must be one of {sorted(VALID_SOURCES)}",
    )
    has_exact = isinstance(entry.get("version"), str) and entry["version"].strip() != ""
    has_pattern = (
        isinstance(entry.get("versionPattern"), str) and entry["versionPattern"] != ""
    )
    _require(
        has_exact != has_pattern,
        f"{context}: exactly one of version / versionPattern is required",
    )
    if exact_version:
        _require(has_exact, f"{context}: third-party entries need an exact version")
    if has_exact:
        _require(len(entry["version"]) <= 400, f"{context}: version is too long")
    if has_pattern:
        pattern = entry["versionPattern"]
        _require(len(pattern) <= 200, f"{context}: versionPattern is too long")
        _require(
            pattern.startswith("^") and pattern.endswith("$"),
            f"{context}: versionPattern must be anchored with ^ and $",
        )
        try:
            re.compile(pattern)
        except re.error as exc:
            raise AuthorityError(f"{context}: invalid versionPattern: {exc}") from exc
    rows = entry.get("requiredForRows", [])
    _require(isinstance(rows, list), f"{context}: requiredForRows must be a list")
    _require(len(rows) <= 64, f"{context}: requiredForRows is too long")
    for row_id in rows:
        _require(
            isinstance(row_id, str) and _ROW_ID_RE.match(row_id) is not None,
            f"{context}: requiredForRows entry {row_id!r} is malformed",
        )
    _require(len(set(rows)) == len(rows), f"{context}: requiredForRows has duplicates")


def compile_version_pattern(entry: dict[str, Any]) -> re.Pattern[str] | None:
    pattern = entry.get("versionPattern")
    if not isinstance(pattern, str):
        return None
    body = pattern[1:-1] if pattern.startswith("^") and pattern.endswith("$") else pattern
    return re.compile(r"\A" + body + r"\Z")


# ── CLI ────────────────────────────────────────────────────────────────────


def _write_authority(path: Path, document: dict[str, Any]) -> None:
    text = json.dumps(document, indent=2, sort_keys=False, ensure_ascii=False) + "\n"
    path.parent.mkdir(parents=True, exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as stream:
        stream.write(text)


def _load_committed(path: Path) -> dict[str, Any]:
    if not path.is_file():
        raise AuthorityError(f"committed dependency authority missing: {path}")
    raw = path.read_bytes()
    if len(raw) > MAX_AUTHORITY_BYTES:
        raise AuthorityError(f"{path.name}: {len(raw)} bytes exceeds {MAX_AUTHORITY_BYTES}")
    return json.loads(raw.decode("utf-8"))


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--repo-root", type=Path, default=REPO_ROOT)
    parser.add_argument(
        "--out",
        type=Path,
        default=None,
        help=f"authority path (default: <repo-root>/{AUTHORITY_RELPATH})",
    )
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--generate", action="store_true", help="write the authority")
    mode.add_argument(
        "--check",
        action="store_true",
        help="re-derive from the manifest and fail on any drift",
    )
    args = parser.parse_args(argv)

    repo_root = args.repo_root.resolve()
    out_path = args.out if args.out is not None else repo_root / AUTHORITY_RELPATH

    try:
        if args.generate:
            existing_runtime: list[dict[str, Any]] | None = None
            if out_path.is_file():
                existing = _load_committed(out_path)
                if isinstance(existing.get("platformRuntime"), list):
                    existing_runtime = existing["platformRuntime"]
            document = build_authority(repo_root, platform_runtime=existing_runtime)
            validate_authority_document(document)
            Authority(document)
            _write_authority(out_path, document)
            print(
                f"Wrote {out_path} "
                f"({len(document['thirdParty'])} third-party, "
                f"{len(document['platformRuntime'])} platform-runtime entries)"
            )
            return 0

        committed = validate_authority_document(_load_committed(out_path))
        Authority(committed)
        derived = build_authority(
            repo_root, platform_runtime=committed["platformRuntime"]
        )
        if committed != derived:
            print(
                "FAIL: dependency authority has drifted from "
                f"{LOCK_RELPATH}. Regenerate with:\n"
                "  python Tools/platform-cert/dependency_authority.py --generate",
                file=sys.stderr,
            )
            for line in _describe_drift(committed, derived):
                print(f"  X {line}", file=sys.stderr)
            return 1
        print(
            f"PASS: dependency authority matches {LOCK_RELPATH} "
            f"({len(committed['thirdParty'])} third-party entries)"
        )
        return 0
    except AuthorityError as exc:
        print(f"FATAL: {exc}", file=sys.stderr)
        return 1
    except (OSError, json.JSONDecodeError, UnicodeDecodeError) as exc:
        print(f"FATAL: cannot read dependency authority: {exc}", file=sys.stderr)
        return 1


def _describe_drift(committed: dict[str, Any], derived: dict[str, Any]) -> list[str]:
    lines: list[str] = []
    if committed.get("sourceSha256") != derived.get("sourceSha256"):
        lines.append(
            f"{LOCK_RELPATH} digest changed: recorded "
            f"{str(committed.get('sourceSha256'))[:12]}, measured "
            f"{str(derived.get('sourceSha256'))[:12]}"
        )
    old = {(e["name"], e["version"]) for e in committed.get("thirdParty", [])}
    new = {(e["name"], e["version"]) for e in derived.get("thirdParty", [])}
    for name, version in sorted(new - old):
        lines.append(f"manifest now declares {name} at {version}")
    for name, version in sorted(old - new):
        lines.append(f"authority still records {name} at {version}")
    return lines or ["authority and manifest differ in a field not summarised above"]


if __name__ == "__main__":
    sys.exit(main())
