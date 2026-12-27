"""Select the Windows engine's native ABI from its COFF library index.

Use the compiler's exact decorated spellings for the current feature set and
architecture. Only named entry points and SDK classes belong to this DLL.
Exporting the entire archive would publish compiler internals, data and STL
instantiations and would exceed the 65,535-entry PE export limit.
"""
from __future__ import annotations

import argparse
from pathlib import Path
import re
import struct


def archive_symbols(path: Path):
    """Read the first linker member (big-endian offset table and NUL-terminated names)."""
    with path.open("rb") as stream:
        header = stream.read(68)
        if (len(header) != 68 or header[:8] != b"!<arch>\n" or header[8:24].rstrip() != b"/"
                or header[66:] != b"`\n"):
            raise ValueError("missing COFF archive linker member")
        size = int(header[56:66])
        if not 4 <= size <= min(path.stat().st_size - 68, 256 * 1024 * 1024):
            raise ValueError("invalid linker member size")
        count, = struct.unpack(">I", stream.read(4))
        table_size = size - 4 - 4 * count
        if table_size < count:
            raise ValueError("invalid linker symbol count")
        stream.seek(4 * count, 1)
        table = stream.read(table_size)
        if len(table) != table_size:
            raise ValueError("truncated linker member")
    start = 0
    for _ in range(count):
        stop = table.index(b"\0", start)
        name = table[start:stop]
        if name.isascii():
            yield name.decode("ascii")
        start = stop + 1


def msvc_function(name: str):
    # Ordinary methods, non-member functions, constructors/destructors and copy/move operator=.
    # Exclude data (0..4), vftables, compiler helpers, templates and other operators.
    match = re.match(r"^\?(?:\?([014])|(\w+)@)((?:\w+@)*)@([A-Z])", name)
    if not match:
        return None
    special, function, scope, _ = match.groups()
    parts = scope.rstrip("@").split("@")
    if special == "4":
        if not parts or not parts[0]:
            return None
        function = "operator="
    elif special:
        function = ("~" if special == "1" else "") + parts[0]
    return "::".join(reversed(parts)) or "::", function


def _consume_itanium_abi_tags(name: str, pos: int):
    while name.startswith("B", pos):
        pos += 1
        start = pos
        while pos < len(name) and name[pos].isdigit():
            pos += 1
        if pos == start:
            return None
        tag_len = int(name[start:pos])
        if not 0 < tag_len <= len(name) - pos:
            return None
        pos += tag_len
    return pos


def _read_itanium_names(name: str, pos: int):
    parts = []
    while pos < len(name) and name[pos].isdigit():
        start = pos
        while pos < len(name) and name[pos].isdigit():
            pos += 1
        size = int(name[start:pos])
        if not 0 < size <= len(name) - pos:
            return None, pos
        parts.append(name[pos:pos + size])
        pos += size
        pos = _consume_itanium_abi_tags(name, pos)
        if pos is None:
            return None, 0
    return parts, pos


def mingw_function(name: str):
    """Read the length-prefixed scope and method of an ordinary MinGW C++ symbol."""
    if name.startswith(("_ZTI", "_ZTV")):
        pos = 4
        nested = name.startswith("N", pos)
        if nested:
            pos += 1
        parts, pos = _read_itanium_names(name, pos)
        if not parts:
            return None
        if nested:
            if not name.startswith("E", pos):
                return None
            pos += 1
        if pos != len(name):
            return None
        return "::".join(parts), "__typeinfo__"
    if not name.startswith("_Z"):
        return None
    pos = 2
    nested = name.startswith("N", pos)
    if nested:
        pos += 1
        while pos < len(name) and name[pos] in "rVKRO":
            pos += 1
    parts, pos = _read_itanium_names(name, pos)
    if not parts:
        return None
    if nested:
        if name[pos:pos + 2] in {"C1", "C2", "D0", "D1", "D2"}:
            parts.append(("~" if name[pos] == "D" else "") + parts[-1])
            pos += 2
        elif name.startswith("aS", pos):
            parts.append("operator=")
            pos += 2
        pos = _consume_itanium_abi_tags(name, pos)
        if pos is None or not name.startswith("E", pos):
            return None
        pos += 1
    # A function has a parameter encoding, even if it is only 'v' for void.
    if pos >= len(name):
        return None
    return "::".join(parts[:-1]) or "::", parts[-1]


def load_api(path: Path) -> dict[str, set[str]]:
    result: dict[str, set[str]] = {}
    for line in path.read_text(encoding="utf8").splitlines():
        fields = line.partition("#")[0].split()
        if fields:
            if len(fields) < 2 or fields[0] == "*":
                raise ValueError(f"invalid runtime export rule: {line}")
            result.setdefault(fields[0], set()).update(fields[1:])
    return result


def select_exports(symbols, api):
    result = set()
    for symbol in symbols:
        entry = msvc_function(symbol) if symbol.startswith("?") else mingw_function(symbol)
        if not entry:
            continue
        scope, function = entry
        methods = api.get(scope, ())
        if "*" in methods or function in methods:
            if not re.fullmatch(r"[A-Za-z0-9_?@$]+", symbol):
                raise ValueError(f"unsupported export spelling: {symbol}")
            result.add(symbol)
    if not 0 < len(result) < 65536:
        raise ValueError(f"invalid runtime export count: {len(result)}")
    return sorted(result)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--library", type=Path, required=True)
    parser.add_argument("--api", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    exports = select_exports(archive_symbols(args.library), load_api(args.api))
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text("EXPORTS\n" + "".join(f"    {s}\n" for s in exports), encoding="ascii")
    print(f"SparkRuntime: selected {len(exports)} native Windows exports")


if __name__ == "__main__":
    main()
