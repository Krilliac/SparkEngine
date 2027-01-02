#!/usr/bin/env python3
"""Static Initialize coverage for engine/editor production sources.

Default: require a production translation-unit reference (including a method
definition, as in the original check) or an inline definition. Reject any new
or stale entry in the inventory of missing caller/factory sites. --strict
fails even on inherited findings. Neither mode proves runtime reachability
or which preprocessor branches are active.
"""

from __future__ import annotations

import argparse
import json
import os
import re
import sys
from collections import Counter
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Tools"))
from validate_test_warnings import strip_comments_and_literals


# Consume the complete declaration so default arguments (= 0, = {}) cannot
# be mistaken for a pure virtual method or a scope boundary.
SCOPES = re.compile(
    r"\bnamespace\s+(?P<namespace>\w+(?:::\w+)*)\s*\{"
    r"|\b(?:class|struct)\s+(?:SPARK_\w+\s+)?(?P<owner>\w+)\s*(?:final\s*)?(?::[^;{}]*)?\{"
    r"|\b(?:void|bool|int|HRESULT)\s+Initialize\s*\([^;]*?\)\s*"
    r"(?:\b(?:const|override|final|noexcept)\s*)*(?P<end>=\s*(?:0|delete)\s*;|;|\{)"
    r"|[{}]"
)
NON_CODE = re.compile(r"^[ \t]*#.*$|\b(?:class|struct)\s+\w+\s*;", re.MULTILINE)
DEFINITION = re.compile(r"\b(?:void|bool|int|HRESULT)\s+(?:\w+::)*(\w+)\s*::\s*Initialize\s*\(")
DIRECT = re.compile(r"\b((?:\w+::)*\w+)\s*::\s*(?:(?:GetInstance|Instance|Get)\s*\(\s*\)\s*(?:\.|->)\s*)?Initialize\s*\(")
FACTORY = re.compile(r"\b(?:make_unique|make_shared|RegisterSystem)\s*<\s*((?:\w+::)*\w+)\s*>\s*\(")
INSTANCE = re.compile(r"\b(\w+)\s*(?:\.|->)\s*Initialize\s*\(")
BINDING = re.compile(r"\b((?:\w+::)*\w+)[\s*&]+(\w+)\s*[,;=(){}]")
ALIAS = re.compile(r"\b(\w+)\s*=\s*((?:\w+::)*\w+)::(?:GetInstance|Instance|Get)\s*\(")


def declarations(code: str):
    """Yield concrete method owners and whether the definition is inline."""
    stack = []
    for match in SCOPES.finditer(code):
        end = match["end"]
        if end and not end.startswith("=") and stack and stack[-1]["owner"]:
            scopes = [scope["namespace"] or scope["owner"] for scope in stack]
            yield "::".join(filter(None, scopes)), end == "{"
        if match[0].endswith("{"):
            stack.append(match)
        elif match[0] == "}" and stack:
            stack.pop()


def callers(code: str) -> set[str]:
    """Look for calls and factories in a different unit from the implementation."""
    found = set(DIRECT.findall(code)) | set(FACTORY.findall(code))
    used = set(INSTANCE.findall(code))
    if used:
        found.update(kind for kind, name in BINDING.findall(code) if name in used)
        found.update(kind for name, kind in ALIAS.findall(code) if name in used)
    defined = set(DEFINITION.findall(code))
    return {name for name in found if short_name(name) not in defined}


def short_name(name: str) -> str:
    return name.split("::")[-1]


def raise_walk_error(error):
    raise error


def sources(root: Path):
    for tree in ("SparkEngine/Source", "SparkEditor/Source"):
        for folder, subdirs, files in os.walk(root / tree, onerror=raise_walk_error):
            subdirs[:] = [name for name in subdirs if name not in {"ThirdParty", "Tests"}]
            for name in files:
                path = Path(folder) / name
                if path.suffix in {".h", ".hpp", ".cpp", ".cc", ".cxx", ".mm"}:
                    yield path.relative_to(root).as_posix(), path.read_text(encoding="utf-8-sig")


def scan(files):
    owners = {}
    references = set()
    independent = set()
    for path, source in files:
        header = path.endswith((".h", ".hpp"))
        if header and "Initialize" not in source:
            continue
        code = NON_CODE.sub(" ", strip_comments_and_literals(source))
        if header:
            local = set()
            for name, inline in declarations(code):
                local.add(short_name(name))
                key = (name, path)
                owners[key] = inline or owners.get(key, False)
            independent.update(name for name in callers(code) if short_name(name) not in local)
        else:
            references.update(re.findall(r"\b[A-Za-z_]\w*\b", code))
            independent.update(callers(code))
    # An unqualified use cannot disambiguate Spark::GamePackager from
    # Spark::Build::GamePackager. Require qualified evidence for collisions.
    counts = Counter(short_name(name) for name, _ in owners)
    called = set()
    for name, _ in owners:
        parts = name.split("::")
        if counts[parts[-1]] == 1:
            # Nested code can omit enclosing namespaces, but a different
            # explicit qualifier is not evidence for this class.
            if any("::".join(parts[i:]) in independent for i in range(len(parts))):
                called.add(name)
        elif len(parts) > 1 and name in independent:
            called.add(name)
    return owners, references, called


def load_inventory(root: Path) -> set[str]:
    data = json.loads((root / "tools/wiring-callers.json").read_text(encoding="utf-8"))
    base = data.get("base") if isinstance(data, dict) else None
    if not isinstance(base, str) or not re.fullmatch(r"[a-f0-9]{40}", base):
        raise ValueError("missing or malformed baseline commit")
    gaps = data.get("missing_callers")
    if not isinstance(gaps, list) or not all(isinstance(gap, str) for gap in gaps) or gaps != sorted(set(gaps)):
        raise ValueError("missing_callers must be a sorted, unique list of owner keys")
    return set(gaps)


def check(root: Path, strict: bool = False) -> int:
    try:
        inherited = load_inventory(root)
        owners, references, independent = scan(sources(root))
    except (OSError, ValueError) as exc:
        print(f"[WIRING] Source or inventory check failed: {exc}", file=sys.stderr)
        return 2
    if not owners or not references:
        print("[WIRING] No systems or production source tokens found", file=sys.stderr)
        return 2

    missing = 0
    gaps = set()
    for (name, path), inline in sorted(owners.items()):
        if not inline and short_name(name) not in references:
            print(f"[WIRING] ERROR: {name} ({path}) has no production implementation-file reference")
            missing += 1
        if name not in independent:
            key = f"{path}:{name}"
            gaps.add(key)
            level = "INHERITED" if key in inherited else "ERROR"
            print(f"[WIRING] {level}: {name} ({path}) has no separate Initialize call or factory detected")
    for stale in sorted(inherited - gaps):
        print(f"[WIRING] ERROR: remove stale caller gap from tools/wiring-callers.json: {stale}")
    print(f"[WIRING] Checked {len(owners)} systems, {missing} missing production references, "
          f"{len(gaps)} without separate call/factory evidence "
          f"({len(gaps - inherited)} new, {len(inherited - gaps)} stale)")
    return int(bool(missing or gaps != inherited or (strict and gaps)))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=["check"], nargs="?")
    parser.add_argument("--strict", action="store_true", help="also fail on missing separate call/factory evidence")
    args = parser.parse_args()
    sys.exit(check(Path(__file__).resolve().parents[1], strict=args.strict))
