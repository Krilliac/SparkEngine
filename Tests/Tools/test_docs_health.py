#!/usr/bin/env python3
"""Hostile fixtures for the DOC-410 documentation evidence contract."""

from __future__ import annotations

import argparse
import contextlib
import hashlib
import io
import json
import os
import shutil
import stat
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path, PurePosixPath
from types import SimpleNamespace
from typing import Any
from unittest import mock

REPO_ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO_ROOT / "tools"))
sys.path.insert(0, str(REPO_ROOT / "tools" / "site-data"))

import docs_contract
import docs_currentness
import assets as site_assets
import common as site_common
import generate as site_generate
import validate_docs_links as links


EXACT_SHA = "a" * 40
COMMITTED_AT = "2026-08-28T00:00:00Z"


def write(path: Path, content: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(content, encoding="utf-8", newline="\n")


def tree_hashes(root: Path) -> dict[str, str]:
    return {
        path.relative_to(root).as_posix(): hashlib.sha256(path.read_bytes()).hexdigest()
        for path in root.rglob("*")
        if path.is_file()
    }


class MiniContract:
    def __init__(self) -> None:
        self.temporary = tempfile.TemporaryDirectory(prefix="docs-contract-fixture-")
        self.root = Path(self.temporary.name)
        self.contract = self.root / "docs" / "generated-docs-manifest.json"
        self.tracked = self.root / ".tracked"
        payload = {
            "schemaVersion": 1,
            "sourceContract": {
                "includeRoots": ["SparkEngine"],
                "extensions": [".h", ".cpp"],
                "headerExtensions": [".h"],
                "excludePrefixes": ["ThirdParty/"],
            },
            "generators": [
                {
                    "id": "api-docs",
                    "script": "generate-api-docs.sh",
                    "mode": "generate",
                    "outputs": [{"path": "docs/api", "tracked": False, "tree": True}],
                }
            ],
        }
        write(self.contract, json.dumps(payload))
        self.header = self.root / "SparkEngine" / "Fixture.h"
        write(
            self.header,
            """/*
class CommentOnly {
};
*/
class SPARK_API ExportedFixture final {
};
class FooBar {
};
#define IDC_SparkEngine 100
#define IDD_SparkEngine_DIALOG 101
#define IDI_SparkEngine 102
""",
        )
        self.tracked.write_bytes(b"SparkEngine/Fixture.h\0")
        self.environment = mock.patch.dict(
            os.environ,
            {
                "SPARK_DOC_TRACKED_PATHS": str(self.tracked),
                "SPARKENGINE_DOC_SOURCE_SHA": EXACT_SHA,
                "SPARKENGINE_DOC_SOURCE_COMMITTED_AT": COMMITTED_AT,
            },
            clear=False,
        )
        self.globals = mock.patch.multiple(
            docs_contract,
            REPO_ROOT=self.root,
            CONTRACT_PATH=self.contract,
        )

    def __enter__(self) -> "MiniContract":
        self.environment.start()
        self.globals.start()
        return self

    def __exit__(self, *args: object) -> None:
        self.globals.stop()
        self.environment.stop()
        self.temporary.cleanup()


class DocsGenerationHostileTests(unittest.TestCase):
    def test_symbol_indexes_link_each_declaration_once_and_keep_all_locations(self) -> None:
        kinds = ("function", "method", "class", "struct", "enum", "macro", "alias", "future-kind")
        rows = [
            docs_contract.Symbol(f"SparkEngine/Part{i}/A.h", i, kind, "SharedName", "Brief")
            for i, kind in enumerate(kinds, 1)
        ]
        pages: dict[str, str] = {}
        with (
            mock.patch.object(docs_contract, "load_symbols", return_value=rows),
            mock.patch.object(docs_contract, "scan_sources", return_value=([], rows, {})),
            mock.patch.object(
                docs_contract, "atomic_write_text", side_effect=lambda path, data: pages.update({path.name: data})
            ),
        ):
            docs_contract.generate_indexes(Path("api"), Path("wiki"))

        aggregate = pages["Symbol-Index.md"]
        self.assertEqual(aggregate.count("| `SharedName` |"), len(rows))
        targets = [
            link["target"]
            for filename, text in pages.items()
            for link in links.extract_links(text, REPO_ROOT / "wiki" / "reference" / filename)
        ]
        for row in rows:
            self.assertIn(row.path, aggregate)
            self.assertEqual(targets.count(f"../../{row.path}#L{row.line}"), 1)
            if row.kind != "future-kind":
                self.assertIn(f"`{row.path}:L{row.line}`", aggregate)
        for filename, _, _, kinds_on_page in docs_contract.INDEX_SPECS:
            if kinds_on_page:
                self.assertIn(f"]({filename})", aggregate)
                for row in rows:
                    if row.kind in kinds_on_page:
                        self.assertIn(f"](../../{row.path}#L{row.line})", pages[filename])

    def test_symbol_tsv_round_trips_briefs_that_contain_quotes(self) -> None:
        # The writer never quotes fields, so a brief opening with '"' must come back verbatim
        # (csv's default quoting used to strip the quotes and fail the source projection check).
        symbols = [
            docs_contract.Symbol("SparkEngine/Source/A.h", 3, "function", "Describe", '"entity #N (\'name\')" label.'),
            docs_contract.Symbol("SparkEngine/Source/A.h", 9, "class", "Quoted", 'Holds a "quoted" word and a trailing "'),
        ]
        with tempfile.TemporaryDirectory(prefix="docs-tsv-quotes-") as directory:
            path = Path(directory) / ".symbols.tsv"
            path.write_text("\n".join("\t".join(value.tsv_row()) for value in symbols) + "\n", encoding="utf-8")
            self.assertEqual(docs_contract.load_symbols(path), symbols)

    def test_duplicate_json_members_are_rejected_by_both_contract_readers(self) -> None:
        with MiniContract() as fixture:
            source = json.loads(fixture.contract.read_text(encoding="utf-8"))
            write(
                fixture.contract,
                "{" +
                '"schemaVersion":1,"schemaVersion":1,' +
                f'"sourceContract":{json.dumps(source["sourceContract"])},' +
                f'"generators":{json.dumps(source["generators"])}' +
                "}",
            )
            with self.assertRaises(docs_contract.ContractError):
                docs_contract.load_contract()
            with self.assertRaises(site_common.SiteDataError):
                site_common.load_json(fixture.contract)

    def test_json_parser_rejects_nonfinite_and_excessive_nesting(self) -> None:
        with tempfile.TemporaryDirectory(prefix="docs-json-hostile-") as directory:
            root = Path(directory)
            path = root / "input.json"
            write(path, '{"value":NaN}')
            with self.assertRaises(docs_contract.ContractError):
                docs_contract.load_bounded_json(path, label="hostile JSON")

            write(
                path,
                "[" * (docs_contract.MAX_JSON_DEPTH + 1)
                + "0"
                + "]" * (docs_contract.MAX_JSON_DEPTH + 1),
            )
            with self.assertRaises(docs_contract.ContractError):
                docs_contract.load_bounded_json(path, label="hostile JSON")

    def test_hardlinked_source_is_rejected_before_scan(self) -> None:
        with MiniContract() as fixture:
            external = fixture.root / "external.h"
            write(external, "class External {}\n")
            fixture.header.unlink()
            try:
                os.link(external, fixture.header)
            except OSError as error:
                self.skipTest(f"hardlinks unavailable: {error}")
            with self.assertRaises(docs_contract.ContractError):
                docs_contract.source_inventory_snapshot()

    def test_reparse_source_directory_is_rejected_before_scan(self) -> None:
        with MiniContract() as fixture:
            external = fixture.root / "external"
            write(external / "Escaped.h", "class Escaped {}\n")
            junction = fixture.root / "SparkEngine" / "Junction"
            try:
                os.symlink(external, junction, target_is_directory=True)
            except OSError as error:
                self.skipTest(f"directory symlinks unavailable: {error}")
            fixture.tracked.write_bytes(b"SparkEngine/Junction/Escaped.h\0")
            with self.assertRaises(docs_contract.ContractError):
                docs_contract.source_inventory_snapshot()

    def test_art_inventory_does_not_consume_snapshot_file_slots(self) -> None:
        with MiniContract() as fixture:
            names = ["Assets/Models/rock.obj", "Assets/Models/rock.mtl", "Assets/Models/rock.json"]
            for name in names:
                write(fixture.root / name, "{}")
            with mock.patch.object(docs_currentness, "REPO_ROOT", fixture.root), \
                 mock.patch.object(docs_currentness, "MAX_COPY_FILES", 1):
                dest = fixture.root / "snapshot"
                dest.mkdir()
                manifest = docs_currentness.copy_snapshot(dest, names, {})
                self.assertEqual(manifest.read_bytes().split(b"\0"), [n.encode() for n in names] + [b""])
                self.assertFalse((dest / names[0]).exists())
                self.assertEqual((dest / names[2]).read_text(), "{}")
                with self.assertRaisesRegex(docs_currentness.CurrentnessError, "file-count bound"):
                    docs_currentness.copy_snapshot(dest, names + ["SparkEngine/Fixture.h"], {})
                (fixture.root / names[0]).unlink()
                with self.assertRaises(docs_currentness.CurrentnessError):
                    docs_currentness.copy_snapshot(dest, names, {})

    def test_source_replacement_between_identity_and_open_is_rejected(self) -> None:
        with MiniContract() as fixture:
            rel = PurePosixPath("SparkEngine/Fixture.h")
            expected = docs_contract.source_inventory_snapshot()[rel]
            replacement = fixture.root / "replacement.h"
            write(replacement, "class RacedExternal {}\n")
            original_open = os.open
            swapped = False

            def race_open(path: str | bytes | os.PathLike[str] | os.PathLike[bytes], flags: int, *args: object) -> int:
                nonlocal swapped
                if not swapped and Path(path) == fixture.header:
                    swapped = True
                    os.replace(replacement, fixture.header)
                return original_open(path, flags, *args)

            with mock.patch.object(docs_contract.os, "open", side_effect=race_open):
                with self.assertRaises(docs_contract.ContractError):
                    docs_contract.read_source(rel, expected)

    def test_currentness_snapshot_rejects_source_replacement_race(self) -> None:
        with MiniContract() as fixture:
            rel = PurePosixPath("SparkEngine/Fixture.h")
            replacement = fixture.root / "replacement.h"
            write(replacement, "class RacedExternal {}\n")
            original_open = os.open
            swapped = False

            def race_open(path: str | bytes | os.PathLike[str] | os.PathLike[bytes], flags: int, *args: object) -> int:
                nonlocal swapped
                if not swapped and Path(path) == fixture.header:
                    swapped = True
                    os.replace(replacement, fixture.header)
                return original_open(path, flags, *args)

            with mock.patch.object(docs_currentness, "REPO_ROOT", fixture.root):
                with mock.patch.object(docs_contract.os, "open", side_effect=race_open):
                    with self.assertRaises(docs_currentness.CurrentnessError):
                        docs_currentness.copy_snapshot(
                            fixture.root / "snapshot",
                            [rel.as_posix()],
                            {rel.as_posix(): "100644"},
                        )

    def test_generated_tree_hardlink_and_over_cap_are_rejected(self) -> None:
        with tempfile.TemporaryDirectory(prefix="docs-generated-hostile-") as directory:
            root = Path(directory)
            api = root / "api"
            external = root / "external.md"
            write(external, "external\n")
            api.mkdir()
            try:
                os.link(external, api / "README.md")
            except OSError as error:
                self.skipTest(f"hardlinks unavailable: {error}")
            with self.assertRaises(docs_contract.ContractError):
                docs_contract.generated_tree_snapshot(api)

            (api / "README.md").unlink()
            write(api / "README.md", "one\n")
            write(api / "second.md", "two\n")
            write(api / "third.md", "three\n")
            with mock.patch.object(docs_contract, "MAX_GENERATED_FILES", 2):
                errors = docs_contract.validate_api_manifest(api)
            self.assertTrue(any("resource bounds" in error for error in errors), errors)

    def test_api_generation_environment_cannot_inherit_output_overrides(self) -> None:
        api_root = Path(tempfile.gettempdir()) / "fixed-api-root"
        with mock.patch.dict(
            os.environ,
            {
                "SPARK_DOC_API_OUTPUT_DIR": "attacker-api",
                "SPARK_FILE_TREE_OUTPUT": "attacker-tree",
                "SPARK_WIKI_DIR": "attacker-wiki",
            },
            clear=False,
        ):
            environment = site_generate.api_generation_environment(EXACT_SHA, COMMITTED_AT, api_root)
        self.assertEqual(environment["SPARK_DOC_API_OUTPUT_DIR"], str(api_root))
        self.assertNotIn("SPARK_FILE_TREE_OUTPUT", environment)
        self.assertNotIn("SPARK_WIKI_DIR", environment)

    def test_currentness_strips_date_overrides_and_preserves_source_identity(self) -> None:
        environments: list[dict[str, str]] = []

        def completed_process(
            _command: list[str],
            *,
            cwd: Path,
            environment: dict[str, str],
            timeout: float,
            label: str,
        ) -> SimpleNamespace:
            del cwd, timeout, label
            environments.append(dict(environment))
            return SimpleNamespace(returncode=0, stdout="", stderr="")

        with tempfile.TemporaryDirectory(prefix="docs-date-provenance-") as directory:
            root = Path(directory)
            with (
                mock.patch.dict(os.environ, {"GENERATED_DATE": "2099-12-31"}, clear=False),
                mock.patch.object(docs_currentness, "find_bash", return_value="bash"),
                mock.patch.object(
                    docs_currentness,
                    "run_bounded_process",
                    side_effect=completed_process,
                ),
            ):
                docs_currentness.run_snapshot(
                    root,
                    root / ".tracked",
                    EXACT_SHA,
                    "2026-08-31T19:31:59-05:00",
                )

        self.assertEqual(
            [environment.get("GENERATED_DATE") for environment in environments],
            [None] * 3,
        )
        self.assertEqual(
            [environment.get("SPARKENGINE_DOC_SOURCE_SHA") for environment in environments],
            [EXACT_SHA] * 3,
        )
        self.assertEqual(
            [environment.get("SPARKENGINE_DOC_SOURCE_COMMITTED_AT") for environment in environments],
            ["2026-08-31T19:31:59-05:00"] * 3,
        )
        self.assertEqual(
            {environment.get("PYTHONDONTWRITEBYTECODE") for environment in environments},
            {"1"},
        )

    def test_tracked_codebase_statistics_excludes_calendar_time(self) -> None:
        script = (REPO_ROOT / "docs" / "update-codebase-stats.sh").read_text(encoding="utf-8")
        page = (REPO_ROOT / "wiki" / "advanced" / "Codebase-Statistics.md").read_text(
            encoding="utf-8"
        )
        self.assertNotIn("GENERATED_DATE", script)
        self.assertNotIn("date -u", script)
        self.assertNotRegex(
            page,
            r"(?m)^Comprehensive metrics.*Updated [0-9]{4}-[0-9]{2}-[0-9]{2}\.$",
        )

    def test_windows_prefers_installed_git_bash_over_wsl_shim(self) -> None:
        with tempfile.TemporaryDirectory(prefix="docs-bash-selection-") as directory:
            git_bash = Path(directory) / "bash.exe"
            git_bash.write_text("trusted", encoding="utf-8")
            with (
                mock.patch.object(docs_currentness, "WINDOWS_HOST", True, create=True),
                mock.patch.object(docs_currentness, "GIT_BASH_PATH", str(git_bash), create=True),
                mock.patch.object(
                    docs_currentness.shutil,
                    "which",
                    return_value=r"C:\WindowsApps\bash.exe",
                ),
            ):
                selected = docs_currentness.find_bash(allow_override=False)
        self.assertEqual(str(git_bash), selected)

    def test_bounded_process_timeout_terminates_descendants_promptly(self) -> None:
        child = (
            "import subprocess,sys,time; "
            "subprocess.Popen([sys.executable,'-c','import time; time.sleep(10)']); "
            "time.sleep(10)"
        )
        started = time.monotonic()
        with self.assertRaises(site_generate.SiteDataError):
            site_generate.run_bounded_process(
                [sys.executable, "-c", child],
                cwd=REPO_ROOT,
                environment=os.environ.copy(),
                timeout=1,
                label="hostile timeout fixture",
            )
        self.assertLess(time.monotonic() - started, 5.0)

    def test_bounded_process_timeout_prevents_descendant_post_timeout_write(self) -> None:
        with tempfile.TemporaryDirectory(prefix="docs-timeout-tree-") as directory:
            marker = Path(directory) / "escaped.txt"
            grandchild = (
                "import pathlib,time; "
                "time.sleep(2); "
                f"pathlib.Path({str(marker)!r}).write_text('escaped', encoding='utf-8')"
            )
            parent = (
                "import subprocess,sys,time; "
                f"subprocess.Popen([sys.executable, '-c', {grandchild!r}]); "
                "time.sleep(10)"
            )
            with self.assertRaises(site_generate.SiteDataError):
                site_generate.run_bounded_process(
                    [sys.executable, "-c", parent],
                    cwd=REPO_ROOT,
                    environment=os.environ.copy(),
                    timeout=0.5,
                    label="hostile descendant timeout fixture",
                )
            time.sleep(2.5)
            self.assertFalse(marker.exists(), "timed-out descendant wrote after the process boundary")

    def test_opened_identity_accepts_windows_handle_permission_projection_only(self) -> None:
        path_identity = docs_contract.FileIdentity(
            device=1, inode=2, mode=stat.S_IFREG | 0o777, size=3,
            mtime_ns=4, ctime_ns=5, nlink=1, attributes=32,
        )
        handle_identity = docs_contract.FileIdentity(
            device=1, inode=2, mode=stat.S_IFREG | 0o666, size=3,
            mtime_ns=4, ctime_ns=999, nlink=1, attributes=32,
        )
        self.assertTrue(docs_contract.opened_identity_matches(path_identity, handle_identity))
        self.assertFalse(
            docs_contract.opened_identity_matches(
                path_identity,
                docs_contract.FileIdentity(
                    device=1, inode=99, mode=stat.S_IFREG | 0o666, size=3,
                    mtime_ns=4, ctime_ns=999, nlink=1, attributes=32,
                ),
            )
        )

    def test_currentness_projection_skips_only_gitlink_directories(self) -> None:
        with tempfile.TemporaryDirectory(prefix="docs-gitlink-projection-") as directory:
            root = Path(directory)
            gitlink = root / "ThirdParty" / "AI" / "recastnavigation"
            gitlink.mkdir(parents=True)
            ordinary_directory = root / "SparkEngine" / "ordinary-directory"
            ordinary_directory.mkdir(parents=True)
            ordinary_file = root / "SparkEngine" / "ordinary-file.h"
            write(ordinary_file, "#pragma once\n")
            with mock.patch.object(docs_currentness, "REPO_ROOT", root):
                projection = docs_currentness.working_tree_projection(
                    ["ThirdParty/AI/recastnavigation", "SparkEngine/ordinary-file.h"],
                    {
                        "ThirdParty/AI/recastnavigation": "160000",
                        "SparkEngine/ordinary-file.h": "100644",
                    },
                )
                with self.assertRaises(docs_currentness.CurrentnessError) as caught:
                    docs_currentness.working_tree_projection(
                        ["SparkEngine/ordinary-directory"],
                        {"SparkEngine/ordinary-directory": "100644"},
                    )
            self.assertEqual(
                {"SparkEngine/ordinary-file.h": hashlib.sha256(ordinary_file.read_bytes()).hexdigest()},
                projection,
            )
            self.assertIn("not a regular non-reparse file", str(caught.exception))

    def test_undeclared_isolated_output_is_rejected(self) -> None:
        with tempfile.TemporaryDirectory(prefix="docs-undeclared-output-") as directory:
            root = Path(directory)
            first = root / "first"
            second = root / "second"
            for snapshot in (first, second):
                write(snapshot / "tracked.md", "tracked\n")
                write(snapshot / "docs" / "api" / "README.md", "generated\n")
                write(snapshot / "docs" / "unlisted.md", "undeclared\n")
            write(root / "tracked.md", "tracked\n")
            contract = {
                "schemaVersion": 1,
                "generators": [
                    {
                        "id": "api-docs",
                        "script": "generate-api-docs.sh",
                        "mode": "generate",
                        "outputs": [
                            {"path": "docs/api", "tracked": False, "tree": True},
                        ],
                    },
                ],
            }
            with mock.patch.object(docs_currentness, "REPO_ROOT", root):
                with self.assertRaisesRegex(
                    docs_currentness.CurrentnessError,
                    "undeclared generated output",
                ):
                    docs_currentness.compare_outputs(
                        contract,
                        first,
                        second,
                        ["tracked.md"],
                    )

    def test_windows_case_variant_of_tracked_input_is_not_undeclared(self) -> None:
        with tempfile.TemporaryDirectory(prefix="docs-case-variant-") as directory:
            root = Path(directory)
            first = root / "first"
            second = root / "second"
            for snapshot in (first, second):
                write(snapshot / "Tools" / "api-changelog.py", "tracked\n")
                write(snapshot / "docs" / "api" / "README.md", "generated\n")
            write(root / "tools" / "api-changelog.py", "tracked\n")
            contract = {
                "schemaVersion": 1,
                "generators": [
                    {
                        "id": "api-docs",
                        "script": "generate-api-docs.sh",
                        "mode": "generate",
                        "outputs": [
                            {"path": "docs/api", "tracked": False, "tree": True},
                        ],
                    },
                ],
            }
            with (
                mock.patch.object(docs_currentness, "CASE_INSENSITIVE_TRACKED_PATHS", True),
                mock.patch.object(docs_currentness, "REPO_ROOT", root),
            ):
                docs_currentness.compare_outputs(
                    contract,
                    first,
                    second,
                    ["tools/api-changelog.py"],
                )

    def test_newer_readme_cannot_hide_stale_source_or_missing_page(self) -> None:
        with MiniContract() as fixture:
            api = fixture.root / "docs" / "api"
            wiki = fixture.root / "wiki"
            docs_contract.generate_api(api)
            docs_contract.generate_indexes(api, wiki)
            docs_contract.generate_file_tree(wiki / "reference" / "File-Tree.md")
            readme = api / "README.md"
            future = time.time() + 86400
            os.utime(readme, (future, future))
            write(fixture.header, "#define IDC_SparkEngine 100\n")
            errors = docs_contract.validate_source_contract(api, wiki)
            self.assertTrue(
                any("symbol TSV differs" in error or "index" in error for error in errors),
                errors,
            )
            generated_page = api / "SparkEngine" / "Fixture.md"
            generated_page.unlink()
            errors = docs_contract.validate_source_contract(api, wiki)
            self.assertTrue(any("manifest" in error.lower() for error in errors), errors)

    def test_two_isolated_api_generations_are_byte_identical(self) -> None:
        with MiniContract() as fixture:
            first = fixture.root / "first"
            second = fixture.root / "second"
            docs_contract.generate_api(first)
            docs_contract.generate_api(second)
            self.assertEqual(tree_hashes(first), tree_hashes(second))

    def test_comment_export_substring_and_macro_tokens_are_exact(self) -> None:
        rel = PurePosixPath("SparkEngine/Fixture.h")
        source = """/*
class Fabricated {
};
*/
class SPARK_API ExportedFixture final {};
class FooBar {};
#define IDC_SparkEngine 100
#define IDD_SparkEngine_DIALOG 101
#define IDI_SparkEngine 102
"""
        symbols = docs_contract.extract_symbols(rel, source)
        names = {symbol.name for symbol in symbols}
        self.assertIn("ExportedFixture", names)
        self.assertIn("FooBar", names)
        self.assertNotIn("Foo", names)
        self.assertNotIn("Fabricated", names)
        self.assertTrue(
            {"IDC_SparkEngine", "IDD_SparkEngine_DIALOG", "IDI_SparkEngine"} <= names
        )
        self.assertFalse({"IDC_S", "IDD_S", "IDI_S"} & names)

    def test_missing_generator_cannot_report_pass_or_zero_failures(self) -> None:
        with tempfile.TemporaryDirectory(prefix="health-fixture-") as directory:
            root = Path(directory)
            results = root / "results.tsv"
            rows = [
                f"{generator}\tcurrent\tok"
                for generator in docs_currentness.REQUIRED_GENERATORS[:-1]
            ]
            write(results, "\n".join(rows) + "\n")
            output = root / "health.json"
            args = SimpleNamespace(
                source_sha=EXACT_SHA,
                source_committed_at=COMMITTED_AT,
                started_at=COMMITTED_AT,
                mode="update",
                results=results,
                output=output,
                exit_code=0,
            )
            docs_currentness.write_health(args)
            health = json.loads(output.read_text(encoding="utf-8"))
            self.assertEqual("fail", health["overall"])
            self.assertEqual(1, health["failures"])
            self.assertEqual("missing", health["results"][-1]["status"])

    def test_health_rejects_duplicate_generator_rows(self) -> None:
        with tempfile.TemporaryDirectory(prefix="health-duplicate-") as directory:
            root = Path(directory)
            results = root / "results.tsv"
            generator = docs_currentness.REQUIRED_GENERATORS[0]
            write(results, f"{generator}\tcurrent\tok\n{generator}\tcurrent\tok\n")
            args = SimpleNamespace(
                source_sha=EXACT_SHA,
                source_committed_at=COMMITTED_AT,
                started_at=COMMITTED_AT,
                mode="update",
                results=results,
                output=root / "health.json",
                exit_code=0,
            )
            with self.assertRaises(docs_currentness.CurrentnessError):
                docs_currentness.write_health(args)

    def test_nonzero_master_exit_cannot_report_zero_failures(self) -> None:
        with tempfile.TemporaryDirectory(prefix="health-exit-") as directory:
            root = Path(directory)
            results = root / "results.tsv"
            write(
                results,
                "".join(
                    f"{generator}\tcurrent\tok\n"
                    for generator in docs_currentness.REQUIRED_GENERATORS
                ),
            )
            output = root / "health.json"
            args = SimpleNamespace(
                source_sha=EXACT_SHA,
                source_committed_at=COMMITTED_AT,
                started_at=COMMITTED_AT,
                mode="update",
                results=results,
                output=output,
                exit_code=7,
            )
            self.assertFalse(docs_currentness.write_health(args))
            health = json.loads(output.read_text(encoding="utf-8"))
            self.assertEqual("fail", health["overall"])
            self.assertEqual(1, health["failures"])
            self.assertEqual(7, health["exitCode"])
            self.assertEqual("failed", health["results"][-1]["status"])

    def test_failed_result_forces_nonzero_health_exit(self) -> None:
        with tempfile.TemporaryDirectory(prefix="health-result-") as directory:
            root = Path(directory)
            results = root / "results.tsv"
            rows = [
                f"{generator}\t{'failed' if index == 0 else 'current'}\tresult\n"
                for index, generator in enumerate(docs_currentness.REQUIRED_GENERATORS)
            ]
            write(results, "".join(rows))
            output = root / "health.json"
            args = SimpleNamespace(
                source_sha=EXACT_SHA,
                source_committed_at=COMMITTED_AT,
                started_at=COMMITTED_AT,
                mode="update",
                results=results,
                output=output,
                exit_code=0,
            )
            self.assertFalse(docs_currentness.write_health(args))
            health = json.loads(output.read_text(encoding="utf-8"))
            self.assertEqual("fail", health["overall"])
            self.assertEqual(1, health["failures"])
            self.assertEqual(1, health["exitCode"])


class CurrentnessRejectionTests(unittest.TestCase):
    """Exercise byte comparisons and the real tracked-tree mutation guard."""

    def test_declared_output_comparisons_fail_closed(self) -> None:
        for case, message in (
            ("stale", "tracked generated output is stale"),
            ("file", "generated file is nondeterministic"),
            ("tree", "generated tree is nondeterministic"),
            ("undeclared", "undeclared tracked output"),
        ):
            with self.subTest(case=case), tempfile.TemporaryDirectory(prefix="docs-currentness-") as temporary:
                root = Path(temporary)
                first, second = root / "first", root / "second"
                relative = "docs/generated/page.md"
                for directory in (root, first, second):
                    write(directory / relative, "current\n")
                if case == "stale":
                    write(root / relative, "old\n")
                elif case == "undeclared":
                    for directory in (first, second):
                        write(directory / relative, "changed\n")
                else:
                    write(second / relative, "different\n")
                output = {"path": relative, "tracked": True}
                if case == "tree":
                    output = {"path": "docs/generated", "tracked": False, "tree": True}
                contract = {"generators": [{"outputs": [] if case == "undeclared" else [output]}]}
                with mock.patch.object(docs_currentness, "REPO_ROOT", root):
                    with self.assertRaisesRegex(docs_currentness.CurrentnessError, message):
                        docs_currentness.compare_outputs(contract, first, second, [relative])

    def test_check_rejects_tracked_tree_mutation(self) -> None:
        with tempfile.TemporaryDirectory(prefix="docs-mutation-") as temporary:
            root = Path(temporary)
            write(root / "tracked.md", "before\n")

            def mutate(*args: object) -> None:
                write(root / "tracked.md", "after\n")

            with mock.patch.object(docs_currentness, "REPO_ROOT", root), \
                 mock.patch.object(docs_currentness, "load_contract", return_value={"generators": []}), \
                 mock.patch.object(docs_currentness, "exact_identity", return_value=(EXACT_SHA, COMMITTED_AT)), \
                 mock.patch.object(docs_currentness, "tracked_inventory", return_value=(
                     ["tracked.md"], {"tracked.md": "100644"})), \
                 mock.patch.object(docs_currentness, "copy_snapshot"), \
                 mock.patch.object(docs_currentness, "run_snapshot", side_effect=mutate), \
                 mock.patch.object(docs_currentness, "validate_health"), \
                 mock.patch.object(docs_currentness, "compare_outputs"):
                with self.assertRaisesRegex(docs_currentness.CurrentnessError, "mutated the tracked working tree"):
                    docs_currentness.check_currentness(EXACT_SHA, COMMITTED_AT)


class LinkFixture:
    def __init__(self) -> None:
        self.temporary = tempfile.TemporaryDirectory(prefix="docs-link-fixture-")
        self.root = Path(self.temporary.name)
        self.docs = self.root / "docs"
        self.api = self.docs / "api"
        write(self.docs / "Guide.md", "# Guide\n")
        write(self.api / "README.md", "# API Home\n")
        self.refresh_manifest()
        self.catalog = {
            "include": {
                "rootDocuments": [],
                "recursiveMarkdownRoots": ["docs"],
            },
            "excludePrefixes": [],
            "excludePaths": [],
            "routeOverrides": {},
        }
        self.patch = mock.patch.object(links, "REPO_ROOT", self.root)

    def refresh_manifest(self) -> None:
        rows = []
        total = 0
        for path in sorted(self.api.rglob("*")):
            if not path.is_file() or path.name == ".manifest.json":
                continue
            payload = path.read_bytes()
            total += len(payload)
            rows.append(
                {
                    "path": path.relative_to(self.api).as_posix(),
                    "bytes": len(payload),
                    "sha256": hashlib.sha256(payload).hexdigest(),
                }
            )
        write(
            self.api / ".manifest.json",
            json.dumps(
                {
                    "schemaVersion": 1,
                    "sourceCommit": EXACT_SHA,
                    "files": rows,
                    "fileCount": len(rows),
                    "totalBytes": total,
                }
            ),
        )

    def __enter__(self) -> "LinkFixture":
        self.patch.start()
        return self

    def __exit__(self, *args: object) -> None:
        self.patch.stop()
        self.temporary.cleanup()


class DocsLinksHostileTests(unittest.TestCase):
    def test_missing_images_are_rejected(self) -> None:
        for markup in ('![alt](missing.png)', '<img src="missing.png">', '<source src="missing.png">'):
            with self.subTest(markup=markup), LinkFixture() as fixture:
                write(fixture.docs / "Guide.md", "# Guide\n\n" + markup + "\n")
                errors = links.validate_docs_links(
                    fixture.catalog, generated_root=fixture.api, source_sha=EXACT_SHA,
                )
                self.assertTrue(any("target does not exist" in row["error"] for row in errors), errors)

    def test_present_images_resolve(self) -> None:
        with LinkFixture() as fixture:
            (fixture.docs / "present.png").write_bytes(b"image fixture")
            write(fixture.docs / "Guide.md", '# Guide\n![alt](present.png)\n<img src="present.png">\n')
            self.assertEqual([], links.validate_docs_links(
                fixture.catalog, generated_root=fixture.api, source_sha=EXACT_SHA,
            ))

    def test_source_line_anchor_bounds(self) -> None:
        for anchor, valid in (("L3", True), ("L1-L3", True), ("L999", False), ("L1-L999", False)):
            with self.subTest(anchor=anchor), LinkFixture() as fixture:
                write(fixture.docs / "Target.md", "# Target\nsecond\nthird\n")
                write(fixture.docs / "Guide.md", f"# Guide\n[x](Target.md#{anchor})\n")
                errors = links.validate_docs_links(
                    fixture.catalog, generated_root=fixture.api, source_sha=EXACT_SHA,
                )
                if valid:
                    self.assertEqual([], errors)
                else:
                    self.assertTrue(any("source line anchor exceeds" in row["error"] for row in errors), errors)

    def test_clean_clone_without_generated_api_never_passes(self) -> None:
        # A clean clone tracks no docs/api. Every link into it is unverifiable, so the run must
        # fail and say "unchecked" rather than blame the author or pass silently.
        for markup in ("[API](api/README.md)", "[API home](api/)", "[manifest](api/.manifest.json)"):
            with self.subTest(markup=markup), LinkFixture() as fixture:
                shutil.rmtree(fixture.api)
                write(fixture.docs / "Guide.md", "# Guide\n\n" + markup + "\n")
                errors = links.validate_docs_links(
                    fixture.catalog, generated_root=fixture.api, source_sha=EXACT_SHA,
                )
                messages = [row["error"] for row in errors]
                self.assertIn("generated API root is missing or unsafe", messages, errors)
                self.assertIn(links.GENERATED_UNCHECKED_ERROR, messages, errors)
                self.assertFalse(any("target does not exist" in message for message in messages), errors)

    def test_clean_clone_without_any_api_link_still_fails(self) -> None:
        with LinkFixture() as fixture:
            shutil.rmtree(fixture.api)
            errors = links.validate_docs_links(
                fixture.catalog, generated_root=fixture.api, source_sha=EXACT_SHA,
            )
            self.assertEqual(["generated API root is missing or unsafe"], [row["error"] for row in errors])

    def test_generated_api_present_resolves_the_same_links(self) -> None:
        with LinkFixture() as fixture:
            write(fixture.docs / "Guide.md", "# Guide\n\n[API](api/README.md)\n")
            self.assertEqual([], links.validate_docs_links(
                fixture.catalog, generated_root=fixture.api, source_sha=EXACT_SHA,
            ))

    def run_main(self, fixture: "LinkFixture", *arguments: str) -> tuple[int, str]:
        output = io.StringIO()
        with mock.patch.object(links, "load_json", return_value=fixture.catalog), \
                mock.patch.object(links, "SITE_CONTRACT_ROOT", fixture.root), \
                contextlib.redirect_stdout(output):
            code = links.main(list(arguments))
        return code, output.getvalue()

    def test_cli_in_a_clean_clone_exits_nonzero_and_labels_unchecked_targets(self) -> None:
        with LinkFixture() as fixture:
            shutil.rmtree(fixture.api)
            write(fixture.docs / "Guide.md", "# Guide\n\n[API](api/README.md)\n")
            code, output = self.run_main(fixture, "--generated-root", str(fixture.api), "--source-sha", EXACT_SHA)
            self.assertEqual(1, code, output)
            self.assertIn("NOT checked", output)
            self.assertNotIn("All documentation links", output)

    def test_cli_routes_only_does_not_claim_links_were_valid(self) -> None:
        with LinkFixture() as fixture:
            code, output = self.run_main(fixture, "--routes-only")
            self.assertEqual(0, code, output)
            self.assertIn("NOT checked", output)
            self.assertNotIn("All documentation links", output)

    def test_cli_with_generated_api_reports_the_full_pass(self) -> None:
        with LinkFixture() as fixture:
            code, output = self.run_main(fixture, "--generated-root", str(fixture.api), "--source-sha", EXACT_SHA)
            self.assertEqual(0, code, output)
            self.assertIn("All documentation links", output)

    def test_missing_catalog_root_document_is_rejected(self) -> None:
        with LinkFixture() as fixture:
            fixture.catalog["include"]["rootDocuments"] = ["missing.md"]
            errors = links.validate_docs_links(
                fixture.catalog, generated_root=fixture.api, source_sha=EXACT_SHA,
            )
            self.assertTrue(any("root document is missing" in row["error"] for row in errors), errors)

    def test_reference_style_missing_target_is_rejected(self) -> None:
        with LinkFixture() as fixture:
            write(
                fixture.docs / "Guide.md",
                "# Guide\n\n[missing][ref]\n\n[ref]: missing.md\n",
            )
            errors = links.validate_docs_links(
                fixture.catalog,
                generated_root=fixture.api,
                source_sha=EXACT_SHA,
            )
            self.assertTrue(any("target does not exist" in error["error"] for error in errors), errors)

    def test_undefined_reference_is_rejected(self) -> None:
        with LinkFixture() as fixture:
            write(fixture.docs / "Guide.md", "# Guide\n\n[missing][undefined]\n")
            errors = links.validate_docs_links(
                fixture.catalog,
                generated_root=fixture.api,
                source_sha=EXACT_SHA,
            )
            self.assertTrue(any("no definition" in error["error"] for error in errors), errors)

    def test_nonexistent_generated_target_and_anchor_are_rejected(self) -> None:
        with LinkFixture() as fixture:
            write(
                fixture.docs / "Guide.md",
                "# Guide\n\n"
                "[missing](api/Missing.md)\n"
                "[anchor](api/README.md#not-there)\n",
            )
            errors = links.validate_docs_links(
                fixture.catalog,
                generated_root=fixture.api,
                source_sha=EXACT_SHA,
            )
            rendered = "\n".join(error["error"] for error in errors)
            self.assertIn("manifest", rendered)
            self.assertIn("heading anchor", rendered)

    def test_reference_inline_autolink_and_html_href_resolve(self) -> None:
        with LinkFixture() as fixture:
            write(fixture.docs / "Target.md", "# Target\n\n## Exact Anchor\n")
            write(
                fixture.docs / "Guide.md",
                "# Guide\n\n"
                "[inline](Target.md#exact-anchor)\n"
                "[reference][target]\n"
                "<Target.md#exact-anchor>\n"
                "<a href=\"Target.md#exact-anchor\">HTML</a>\n\n"
                "[target]: Target.md#exact-anchor\n",
            )
            fixture.refresh_manifest()
            errors = links.validate_docs_links(
                fixture.catalog,
                generated_root=fixture.api,
                source_sha=EXACT_SHA,
            )
            self.assertEqual([], errors)

    def test_github_anchors_are_per_document_and_inline_code_is_ignored(self) -> None:
        with LinkFixture() as fixture:
            write(
                fixture.docs / "Guide.md",
                "# Guide — One\n\n[self](#guide--one)\n\n`<windows.h>`\n",
            )
            write(
                fixture.docs / "Other.md",
                "# Other — co_await\n\n[self](#other--co_await)\n",
            )
            errors = links.validate_docs_links(
                fixture.catalog,
                generated_root=fixture.api,
                source_sha=EXACT_SHA,
            )
            self.assertEqual([], errors)

    def test_route_case_collision_is_rejected(self) -> None:
        with LinkFixture() as fixture:
            write(fixture.docs / "Other.md", "# Other\n")
            fixture.catalog["routeOverrides"] = {
                "docs/Guide.md": "same-route",
                "docs/Other.md": "same-route",
            }
            errors = links.validate_docs_routes(fixture.catalog)
            self.assertTrue(any("collision" in error["error"] for error in errors), errors)

    def test_repository_escape_is_rejected(self) -> None:
        with LinkFixture() as fixture:
            write(fixture.docs / "Guide.md", "# Guide\n\n[escape](../../outside.md)\n")
            errors = links.validate_docs_links(
                fixture.catalog,
                generated_root=fixture.api,
                source_sha=EXACT_SHA,
            )
            self.assertTrue(any("escapes repository" in error["error"] for error in errors), errors)

    def test_wrong_case_link_is_rejected_on_every_filesystem(self) -> None:
        with LinkFixture() as fixture:
            write(fixture.docs / "Target.md", "# Target\n")
            write(fixture.docs / "Guide.md", "# Guide\n\n[wrong case](target.md)\n")
            case_insensitive = (fixture.docs / "target.md").exists()
            errors = links.validate_docs_links(
                fixture.catalog,
                generated_root=fixture.api,
                source_sha=EXACT_SHA,
            )
            expected = "target path casing is not exact" if case_insensitive else "target does not exist"
            self.assertTrue(
                any(error["target"] == "target.md" and expected in error["error"] for error in errors),
                errors,
            )

    def test_tracked_index_decides_case_when_directories_differ_only_by_case(self) -> None:
        # A case-insensitive checkout merges tracked Tools/ and tools/ into one
        # on-disk directory, so only the index knows each file's exact spelling.
        with tempfile.TemporaryDirectory(prefix="docs-link-case-") as temporary:
            root = Path(temporary)
            write(root / "Tools" / "x.c", "")
            write(root / "Tools" / "y.c", "")
            tracked = links.TrackedTree(
                frozenset({"tools", "tools/x.c", "Tools", "Tools/y.c"}),
                frozenset({"tools", "tools/x.c", "tools/y.c"}),
            )
            self.assertTrue(links.exact_case(root / "tools" / "x.c", root, tracked))
            self.assertTrue(links.exact_case(root / "Tools" / "y.c", root, tracked))
            self.assertFalse(links.exact_case(root / "TOOLS" / "x.c", root, tracked))
            self.assertFalse(links.exact_case(root / "tools" / "y.c", root, tracked))
            self.assertFalse(links.exact_case(root / "Tools" / "x.c", root, tracked))

    def test_tracked_tree_is_not_loaded_outside_a_repository_root(self) -> None:
        with tempfile.TemporaryDirectory(prefix="docs-link-untracked-") as temporary:
            self.assertIsNone(links.load_tracked_tree(Path(temporary)))


class RepositoryEvidenceTests(unittest.TestCase):
    def test_master_results_honor_safe_tmpdir_when_mktemp_uses_a_symlink(self) -> None:
        with tempfile.TemporaryDirectory(prefix="docs-master-temp-") as directory:
            root = Path(directory).resolve()
            checkout = root / "checkout"
            safe_temp = root / "safe-temp"
            unsafe_link = root / "unsafe-link"
            safe_temp.mkdir()
            try:
                unsafe_link.symlink_to(safe_temp, target_is_directory=True)
            except OSError as error:
                self.skipTest(f"directory symlinks unavailable: {error}")
            for name in ("docs_currentness.py", "docs_contract.py"):
                write(checkout / "tools" / name, (REPO_ROOT / "tools" / name).read_text(encoding="utf-8"))
            write(checkout / "docs" / "update-all-docs.sh",
                  (REPO_ROOT / "docs" / "update-all-docs.sh").read_text(encoding="utf-8"))
            contract = docs_currentness.load_contract()
            write(checkout / "docs" / "generated-docs-manifest.json", json.dumps(contract))
            for generator in contract["generators"]:
                write(checkout / "docs" / generator["script"], "#!/bin/bash\nexit 0\n")
            fake_bin = root / "bin"
            fake_mktemp = fake_bin / "mktemp"
            write(fake_mktemp, '#!/bin/bash\n: > "$UNSAFE_RESULTS"\nprintf "%s\\n" "$UNSAFE_RESULTS"\n')
            fake_mktemp.chmod(0o755)
            health = root / "health.json"
            result = subprocess.run(
                [docs_currentness.find_bash(allow_override=False), str(checkout / "docs" / "update-all-docs.sh"), "update"],
                cwd=checkout,
                env={**os.environ, "PATH": str(fake_bin)+os.pathsep+os.environ["PATH"],
                     "PYTHON": sys.executable, "TMPDIR": str(safe_temp),
                     "UNSAFE_RESULTS": str(unsafe_link / "results.tsv"),
                     "SPARK_DOC_HEALTH_OUTPUT": str(health),
                     "SPARKENGINE_DOC_SOURCE_SHA": EXACT_SHA,
                     "SPARKENGINE_DOC_SOURCE_COMMITTED_AT": COMMITTED_AT},
                capture_output=True, text=True, check=False, timeout=30,
            )
            self.assertEqual(0, result.returncode, result.stdout+result.stderr)
            evidence = json.loads(health.read_text(encoding="utf-8"))
            self.assertEqual("pass", evidence["overall"])
            self.assertEqual(9, evidence["successes"])
            self.assertEqual(0, evidence["failures"])
            self.assertFalse((safe_temp / "results.tsv").exists(), "bare mktemp was called")

    def test_manifest_declares_every_generator_exactly_once(self) -> None:
        contract = docs_currentness.load_contract()
        ids = tuple(row["id"] for row in contract["generators"])
        self.assertEqual(docs_currentness.REQUIRED_GENERATORS, ids)

    def test_wiki_ecs_inventory_is_identical_for_lf_and_crlf_headers(self) -> None:
        with tempfile.TemporaryDirectory(prefix="wiki-ecs-newlines-") as directory:
            root = Path(directory)
            write(root / "docs" / "sync-wiki.sh", (REPO_ROOT / "docs" / "sync-wiki.sh").read_text(encoding="utf-8"))
            for relative in ("SparkEditor/Source/Panels", "Tests", "GameModules"):
                (root / relative).mkdir(parents=True)
            headers = {
                "SparkEngine/Source/Engine/ECS/Components/FixtureComponents.h": (
                    "struct ZuluComponent\n{\n};\n"
                    "struct AlphaComponent\n{\n};\n"
                    "struct AlphaComponentExtra {};\n"
                ),
                "SparkEngine/Source/Engine/ECS/Systems/FixtureSystems.h": (
                    "class ZuluSystem\n{\n};\n"
                    "class AlphaSystem\n{\n};\n"
                    "class AlphaSystemExtra : public AlphaSystem {};\n"
                ),
            }
            page = root / "wiki" / "subsystems" / "Entity-Component-System.md"
            git_bash = Path(r"C:\Program Files\Git\bin\bash.exe")
            command = [str(git_bash if git_bash.is_file() else "bash"), "docs/sync-wiki.sh", "sync"]
            generated = []
            for newline in ("\n", "\r\n"):
                with self.subTest(newline=repr(newline)):
                    for relative, content in headers.items():
                        path = root / relative
                        path.parent.mkdir(parents=True, exist_ok=True)
                        path.write_bytes(content.replace("\n", newline).encode("utf-8"))
                    write(page, "# ECS\n")
                    result = subprocess.run(
                        command,
                        cwd=root,
                        env={**os.environ, "SPARK_WIKI_DIR": str(root / "wiki")},
                        capture_output=True,
                        text=True,
                        check=False,
                        timeout=30,
                    )
                    self.assertEqual(0, result.returncode, result.stderr or result.stdout)
                    published = page.read_bytes()
                    generated.append(published)
                    self.assertEqual(
                        [b"AlphaComponentExtra", b"AlphaComponent", b"ZuluComponent",
                         b"AlphaSystemExtra", b"AlphaSystem", b"ZuluSystem"],
                        [line.split(b"`")[1] for line in published.split(b"\n") if line.startswith(b"| `")],
                    )
                    self.assertNotIn(b"\r", published)
            self.assertEqual(generated[0], generated[1])

    def test_wiki_multiline_sections_work_with_bsd_awk_argument_rules(self) -> None:
        with tempfile.TemporaryDirectory(prefix="wiki-bsd-awk-") as directory:
            root = Path(directory)
            write(root / "docs" / "sync-wiki.sh", (REPO_ROOT / "docs" / "sync-wiki.sh").read_text(encoding="utf-8"))
            for relative in ("SparkEditor/Source/Panels", "Tests", "GameModules"):
                (root / relative).mkdir(parents=True)
            write(root / "SparkEngine/Source/Engine/ECS/Components/FixtureComponents.h",
                  "struct FirstComponent {};\nstruct SecondComponent {};\n")
            write(root / "SparkEngine/Source/Engine/ECS/Systems/FixtureSystems.h",
                  "class FixtureSystem {};\n")
            page = root / "wiki/subsystems/Entity-Component-System.md"
            write(page, "# ECS\nAuthored text stays.\n")
            git_bash = Path(r"C:\Program Files\Git\bin\bash.exe")
            shell = str(git_bash if git_bash.is_file() else "bash")
            actual_awk = subprocess.run([shell, "-c", "command -v awk"],
                                        capture_output=True, text=True, check=True).stdout.strip()
            wrapper = root / "bin/awk"
            write(wrapper, '''#!/bin/bash
# BSD awk rejects embedded newlines in -v string assignments.
assignment=false
for argument in "$@"; do
    if $assignment && [[ "$argument" == *$'\\n'* ]]; then
        echo "awk: newline in string" >&2
        exit 2
    fi
    assignment=false
    [ "$argument" != "-v" ] || assignment=true
done
exec "$SPARK_TEST_REAL_AWK" "$@"
''')
            wrapper.chmod(0o755)
            result = subprocess.run(
                [shell, "docs/sync-wiki.sh", "sync"], cwd=root,
                env={**os.environ, "PATH": str(wrapper.parent) + os.pathsep + os.environ["PATH"],
                     "SPARK_TEST_REAL_AWK": actual_awk, "SPARK_WIKI_DIR": str(root / "wiki")},
                capture_output=True, text=True, check=False, timeout=30,
            )
            self.assertEqual(0, result.returncode, result.stdout + result.stderr)
            self.assertEqual(
                ["FirstComponent", "SecondComponent", "FixtureSystem"],
                [line.split("`")[1] for line in page.read_text(encoding="utf-8").splitlines()
                 if line.startswith("| `")],
            )
            self.assertIn("Authored text stays.", page.read_text(encoding="utf-8"))

    def test_codebase_statistics_retains_named_subsystem_counts(self) -> None:
        with tempfile.TemporaryDirectory(prefix="stats-subsystem-counts-") as directory:
            root = Path(directory)
            for name in ("update-codebase-stats.sh", "codebase-metrics.py", "generated-docs-manifest.json"):
                write(root / "docs" / name, (REPO_ROOT / "docs" / name).read_text(encoding="utf-8"))
            for relative in ("wiki/advanced", "SparkEditor/Source", "SparkEngine/Source/Engine/ECS/Components",
                             "Tests", "Shaders", "Assets", "GameModules", "SparkSDK", "cmake"):
                (root / relative).mkdir(parents=True)
            sources = {
                "SparkEngine/Source/Graphics/Fixture.cpp": "// graphics\n" * 8,
                "SparkEngine/Source/Engine/AI/Fixture.cpp": "// ai\n" * 3,
                "SparkEngine/Source/Engine/2D/Fixture.cpp": "// 2d\n" * 4,
                "SparkEngine/Source/Engine/Physics/Fixture.cpp": "// physics\n" * 5,
                "SparkEngine/Source/Engine/ECS/Systems/ECSystems.h": "class FixtureSystem {};\n",
            }
            for relative, content in sources.items():
                write(root / relative, content)
            write(root / "CMakeLists.txt", "option(ENABLE_FIXTURE \"Fixture\" ON)\n")
            manifest = root / "tracked-paths"
            manifest.write_bytes(b"\0".join(path.encode("utf-8") for path in sources) + b"\0")
            git_bash = Path(r"C:\Program Files\Git\bin\bash.exe")
            result = subprocess.run(
                [str(git_bash if git_bash.is_file() else "bash"), "docs/update-codebase-stats.sh", "generate"],
                cwd=root, env={**os.environ, "SPARK_DOC_TRACKED_PATHS": str(manifest)},
                capture_output=True, text=True, check=False, timeout=30,
            )
            self.assertEqual(0, result.returncode, result.stdout + result.stderr)
            page = (root / "wiki/advanced/Codebase-Statistics.md").read_text(encoding="utf-8")
            for subsystem, lines in (("AI", 3), ("2D", 4), ("Physics", 5), ("ECS", 1)):
                self.assertIn(f"| {subsystem} | {lines} |", page)
            self.assertNotIn("| Networking |", page)

    def test_wiki_test_inventory_includes_all_registered_test_sources(self) -> None:
        with tempfile.TemporaryDirectory(prefix="wiki-test-inventory-") as directory:
            wiki = Path(directory)
            (wiki / "advanced").mkdir(parents=True)
            for relative in (Path("Home.md"), Path("advanced") / "Testing.md"):
                source = REPO_ROOT / "wiki" / relative
                destination = wiki / relative
                destination.write_text(source.read_text(encoding="utf-8"), encoding="utf-8")

            git_bash = Path(r"C:\Program Files\Git\bin\bash.exe")
            command = [str(git_bash if git_bash.is_file() else "bash"), "docs/sync-wiki.sh", "sync"]
            result = subprocess.run(
                command,
                cwd=REPO_ROOT,
                env={**os.environ, "SPARK_WIKI_DIR": str(wiki)},
                capture_output=True,
                text=True,
                check=False,
                timeout=120,
            )
            self.assertEqual(0, result.returncode, result.stderr or result.stdout)
            published = (wiki / "advanced" / "Testing.md").read_text(encoding="utf-8")
            self.assertIn("| `TestMain` | 1 |", published)

    def test_check_paths_are_content_based_and_read_only(self) -> None:
        scripts = {
            name: (REPO_ROOT / "docs" / name).read_text(encoding="utf-8")
            for name in (
                "generate-api-docs.sh",
                "generate-symbol-index.sh",
                "generate-file-tree.sh",
                "generate-class-hierarchy.sh",
            )
        }
        for name, content in scripts.items():
            with self.subTest(script=name):
                self.assertNotIn("-newer", content)
                self.assertRegex(content, r"\b(?:cmp|diff)\b")
        sync = (REPO_ROOT / "docs" / "sync-wiki.sh").read_text(encoding="utf-8")
        self.assertIn("SPARK_WIKI_DIR", sync)
        self.assertNotIn("Restore originals", sync)

    def test_generated_tree_covers_exact_inventory_and_gateway_loc(self) -> None:
        errors = docs_contract.validate_source_contract(
            REPO_ROOT / "docs" / "api",
            REPO_ROOT / "wiki",
        )
        self.assertEqual([], errors)
        gateway = REPO_ROOT / "Tests" / "TestGatewaySecurity.cpp"
        actual_loc = len(gateway.read_text(encoding="utf-8").splitlines())
        self.assertEqual(596, actual_loc)
        tree = (REPO_ROOT / "wiki" / "reference" / "File-Tree.md").read_text(encoding="utf-8")
        self.assertIn(
            f"(../../Tests/TestGatewaySecurity.cpp) - {actual_loc} LOC",
            tree,
        )

    def test_mixed_case_macros_have_no_fabricated_rows(self) -> None:
        rows = docs_contract.load_symbols(REPO_ROOT / "docs" / "api" / ".symbols.tsv")
        names = {row.name for row in rows}
        self.assertTrue(
            {"IDC_SparkEngine", "IDD_SparkEngine_DIALOG", "IDI_SparkEngine"} <= names
        )
        self.assertFalse({"IDC_S", "IDD_S", "IDI_S"} & names)


class PublishedDocumentationHealthTests(unittest.TestCase):
    """The bundle's docs health must be measured evidence, never a fallback."""

    GENERATORS = docs_currentness.REQUIRED_GENERATORS

    def test_currentness_rejects_missing_generator_result(self) -> None:
        with tempfile.TemporaryDirectory(prefix="docs-health-missing-") as temporary:
            path = Path(temporary) / "health.json"
            payload = self.payload()
            write(path, json.dumps(payload))
            docs_currentness.validate_health(path, EXACT_SHA, COMMITTED_AT)
            payload["results"].pop()
            write(path, json.dumps(payload))
            with self.assertRaisesRegex(docs_currentness.CurrentnessError, "every generator exactly once"):
                docs_currentness.validate_health(path, EXACT_SHA, COMMITTED_AT)

    def payload(self, **overrides: object) -> dict:
        base = {
            "schemaVersion": 1,
            "mode": "update",
            "sourceCommit": EXACT_SHA,
            "sourceCommittedAt": COMMITTED_AT,
            "startedAt": COMMITTED_AT,
            "completedAt": COMMITTED_AT,
            "overall": "pass",
            "successes": len(self.GENERATORS),
            "failures": 0,
            "exitCode": 0,
            "results": [
                {"id": identifier, "status": "current", "message": "generator completed successfully"}
                for identifier in self.GENERATORS
            ],
        }
        base.update(overrides)
        return base

    def test_every_declared_generator_appears_exactly_once(self) -> None:
        health = site_generate.summarize_documentation_health(self.payload(), 0, EXACT_SHA)
        self.assertEqual("current", health["status"])
        self.assertEqual(list(self.GENERATORS), [check["name"] for check in health["checks"]])
        self.assertEqual(len(self.GENERATORS), health["successes"])
        self.assertEqual(0, health["failures"])

    def test_a_failed_generator_blocks_current(self) -> None:
        results = [dict(row) for row in self.payload()["results"]]
        results[2] = {"id": results[2]["id"], "status": "failed", "message": "generator exited 1"}
        health = site_generate.summarize_documentation_health(
            self.payload(results=results, successes=len(self.GENERATORS) - 1, failures=1, overall="fail", exitCode=1),
            1,
            EXACT_SHA,
        )
        self.assertEqual("refresh-pending", health["status"])
        self.assertEqual(1, health["failures"])
        stale = [check["name"] for check in health["checks"] if check["status"] != "current"]
        self.assertEqual([self.GENERATORS[2]], stale)

    def test_aggregate_counts_must_agree_with_the_rows(self) -> None:
        results = [dict(row) for row in self.payload()["results"]]
        results[0] = {"id": results[0]["id"], "status": "failed", "message": "generator exited 1"}
        with self.assertRaisesRegex(site_common.SiteDataError, "aggregate counts"):
            site_generate.summarize_documentation_health(self.payload(results=results), 1, EXACT_SHA)

    def test_a_repeated_generator_is_refused(self) -> None:
        results = [dict(row) for row in self.payload()["results"]]
        results[1] = dict(results[0])
        with self.assertRaisesRegex(site_common.SiteDataError, "repeats generators"):
            site_generate.summarize_documentation_health(self.payload(results=results), 0, EXACT_SHA)

    def test_evidence_for_another_commit_is_refused(self) -> None:
        with self.assertRaisesRegex(site_common.SiteDataError, "bound to"):
            site_generate.summarize_documentation_health(self.payload(), 0, "b" * 40)

    def test_empty_results_are_refused(self) -> None:
        with self.assertRaisesRegex(site_common.SiteDataError, "no generator results"):
            site_generate.summarize_documentation_health(self.payload(results=[]), 0, EXACT_SHA)

    def test_a_nonzero_run_is_never_current(self) -> None:
        health = site_generate.summarize_documentation_health(self.payload(), 3, EXACT_SHA)
        self.assertEqual("refresh-pending", health["status"])

    def test_missing_evidence_raises_instead_of_publishing_unknown(self) -> None:
        with tempfile.TemporaryDirectory(prefix="docs-health-evidence-") as temporary:
            missing = Path(temporary) / "absent.json"
            with self.assertRaises(site_common.SiteDataError):
                site_generate.documentation_health_block(EXACT_SHA, True, missing)

    def test_evidence_file_is_consumed_when_supplied(self) -> None:
        with tempfile.TemporaryDirectory(prefix="docs-health-evidence-") as temporary:
            path = Path(temporary) / "health.json"
            path.write_text(json.dumps(self.payload()), encoding="utf-8")
            health = site_generate.documentation_health_block(EXACT_SHA, True, path)
        self.assertEqual("current", health["status"])
        self.assertEqual(len(self.GENERATORS), len(health["checks"]))

    def test_skipping_the_check_is_labelled_skipped(self) -> None:
        health = site_generate.documentation_health_block(EXACT_SHA, False, None)
        self.assertEqual("skipped", health["status"])
        self.assertNotEqual("current", health["status"])

    def test_regeneration_uses_trusted_bash(self) -> None:
        """A Windows Git Bash fallback must reach the isolated health process."""

        observed: list[list[str]] = []

        def write_health(
            command: list[str], *, cwd: Path, environment: dict[str, str], timeout: int, label: str
        ) -> SimpleNamespace:
            observed.append(command)
            self.assertEqual("C:/trusted/bash.exe", command[0])
            self.assertEqual("update", command[-1])
            self.assertEqual("isolated documentation health check", label)
            self.assertEqual(site_generate.DOC_HEALTH_TIMEOUT_SECONDS, timeout)
            self.assertTrue(cwd.name == "checkout")
            Path(environment["SPARK_DOC_HEALTH_OUTPUT"]).write_text(json.dumps(self.payload()), encoding="utf-8")
            return SimpleNamespace(returncode=0)

        successful_git = SimpleNamespace(returncode=0, stdout="", stderr="")
        with mock.patch.object(site_generate, "trusted_bash", return_value="C:/trusted/bash.exe"), \
             mock.patch.object(site_generate, "run_bounded_process", side_effect=write_health), \
             mock.patch.object(site_generate.subprocess, "run", side_effect=[successful_git, successful_git]):
            health = site_generate.documentation_health(EXACT_SHA)

        self.assertEqual("current", health["status"])
        self.assertEqual(1, len(observed))


class AssetIntegrityTests(unittest.TestCase):
    """The --assets gate must fail on tampering, not merely on absence."""

    def package(self, entries: list[dict[str, Any]], files: dict[str, bytes]) -> tuple[Path, list[str]]:
        directory = Path(self.temporary.name)
        for relative, payload in files.items():
            target = directory / "Templates" / "Probe" / "Assets" / relative
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(payload)
        manifest = directory / "Templates" / "Probe" / "Assets" / "manifest.json"
        manifest.write_text(
            json.dumps(
                {
                    "manifestVersion": 1,
                    "package": "Probe",
                    "license": "Spark Open License 1.0",
                    "assets": entries,
                }
            ),
            encoding="utf-8",
        )
        tracked = [f"Templates/Probe/Assets/{name}" for name in files] + [
            "Templates/Probe/Assets/manifest.json"
        ]
        return directory, tracked

    def setUp(self) -> None:
        self.temporary = tempfile.TemporaryDirectory(prefix="asset-integrity-fixture-")
        self.addCleanup(self.temporary.cleanup)

    def findings(self, entries: list[dict[str, Any]], files: dict[str, bytes], tracked: list[str] | None = None) -> list[str]:
        directory, discovered = self.package(entries, files)
        with mock.patch.object(site_assets, "REPO_ROOT", directory):
            results = site_assets.validate_package(
                "Templates/Probe/Assets", frozenset(tracked if tracked is not None else discovered)
            )
        return [message for _, message in results]

    @staticmethod
    def digest(payload: bytes) -> str:
        return hashlib.sha256(payload).hexdigest()

    def test_intact_package_is_clean(self) -> None:
        payload = b"intact\n"
        self.assertEqual(
            [],
            self.findings(
                [{"path": "art.png", "origin": "repository-authored", "sha256": self.digest(payload)}],
                {"art.png": payload},
            ),
        )

    def test_tampered_content_fails(self) -> None:
        messages = self.findings(
            [{"path": "art.png", "origin": "repository-authored", "sha256": self.digest(b"expected")}],
            {"art.png": b"tampered"},
        )
        self.assertTrue(any("differs from its manifest SHA-256" in message for message in messages), messages)

    def test_case_mismatched_reference_fails(self) -> None:
        payload = b"intact\n"
        messages = self.findings(
            [{"path": "Art.png", "origin": "repository-authored", "sha256": self.digest(payload)}],
            {"art.png": payload},
        )
        self.assertTrue(any("resolves to no tracked file" in message for message in messages), messages)

    def test_traversing_and_absolute_references_fail(self) -> None:
        for reference, fragment in (
            ("../escape.png", "traverses outside its package"),
            ("/etc/passwd", "is absolute"),
            ("Models\\block.obj", "uses backslashes"),
        ):
            with self.subTest(reference=reference):
                messages = self.findings(
                    [{"path": reference, "origin": "authored", "sha256": "0" * 64}],
                    {"art.png": b"intact\n"},
                    tracked=["Templates/Probe/Assets/art.png", "Templates/Probe/Assets/manifest.json"],
                )
                self.assertTrue(any(fragment in message for message in messages), messages)

    def test_windows_reserved_asset_reference_fails_before_resolution(self) -> None:
        for reference in ("CON", "CON.txt", "nested/AUX.bin", "LPT9.log"):
            with self.subTest(reference=reference):
                messages = self.findings(
                    [{"path": reference, "origin": "authored", "sha256": "0" * 64}],
                    {"art.png": b"intact\n"},
                )
                self.assertTrue(
                    any("reserved Windows device name" in message for message in messages),
                    messages,
                )

    def test_undeclared_shipped_file_fails(self) -> None:
        payload = b"intact\n"
        messages = self.findings(
            [{"path": "art.png", "origin": "authored", "sha256": self.digest(payload)}],
            {"art.png": payload, "stowaway.bin": b"extra"},
        )
        self.assertTrue(any("no manifest declares it" in message for message in messages), messages)

    def test_directory_reparse_is_rejected_before_asset_hash(self) -> None:
        root = Path(self.temporary.name)
        assets = root / "Templates" / "Probe" / "Assets"
        outside = root / "outside"
        assets.mkdir(parents=True)
        outside.mkdir()
        payload = b"outside payload"
        (outside / "payload.bin").write_bytes(payload)
        reparse = assets / "External"
        try:
            if sys.platform == "win32":
                subprocess.run(
                    ["cmd", "/c", "mklink", "/J", str(reparse), str(outside)],
                    check=True,
                    capture_output=True,
                )
            else:
                reparse.symlink_to(outside, target_is_directory=True)
        except (OSError, subprocess.CalledProcessError) as error:
            self.skipTest(f"directory reparses unavailable: {error}")

        try:
            (assets / "manifest.json").write_text(
                json.dumps(
                    {
                        "manifestVersion": 1,
                        "package": "Probe",
                        "license": "Spark Open License 1.0",
                        "assets": [
                            {
                                "path": "External/payload.bin",
                                "origin": "fixture",
                                "sha256": self.digest(payload),
                            }
                        ],
                    }
                ),
                encoding="utf-8",
            )
            tracked = frozenset(
                {
                    "Templates/Probe/Assets/External/payload.bin",
                    "Templates/Probe/Assets/manifest.json",
                }
            )
            with mock.patch.object(site_assets, "REPO_ROOT", root), mock.patch.object(
                site_assets, "file_digest", wraps=site_assets.file_digest
            ) as digest_mock:
                results = site_assets.validate_package("Templates/Probe/Assets", tracked)
        finally:
            if sys.platform == "win32":
                subprocess.run(["cmd", "/c", "rmdir", str(reparse)], check=False, capture_output=True)
            else:
                reparse.unlink(missing_ok=True)

        messages = [message for _, message in results]
        self.assertTrue(any("reparse" in message.lower() for message in messages), messages)
        digest_mock.assert_not_called()

    def test_manifest_package_identity_must_match_directory(self) -> None:
        payload = b"intact\n"
        directory, _ = self.package(
            [{"path": "art.png", "origin": "authored", "sha256": self.digest(payload)}],
            {"art.png": payload},
        )
        manifest = directory / "Templates" / "Probe" / "Assets" / "manifest.json"
        data = json.loads(manifest.read_text(encoding="utf-8"))
        data["package"] = "DifferentPackage"
        manifest.write_text(json.dumps(data), encoding="utf-8")
        with mock.patch.object(site_assets, "REPO_ROOT", directory):
            results = site_assets.validate_package(
                "Templates/Probe/Assets",
                frozenset(
                    {
                        "Templates/Probe/Assets/art.png",
                        "Templates/Probe/Assets/manifest.json",
                    }
                ),
            )
        messages = [message for _, message in results]
        self.assertTrue(any("package" in message.lower() for message in messages), messages)

    def test_repository_asset_packages_pass_the_real_walk(self) -> None:
        integrity = [
            f"{location}: {message}"
            for location, message in site_assets.validate_assets()
            if not message.startswith("asset package has no manifest.json")
        ]
        self.assertEqual([], integrity)


class TrackedInventoryAndExecutionEvidenceTests(unittest.TestCase):
    """On-disk fixtures for tracked-tree metrics and CTest execution evidence."""

    def test_tracked_inventory_ignores_untracked_sources(self) -> None:
        with tempfile.TemporaryDirectory(prefix="tracked-inventory-") as temporary:
            root = Path(temporary)
            (root / "Source").mkdir()
            (root / "Source" / "tracked.cpp").write_bytes(b"int tracked = 0;\n")
            (root / "Source" / "untracked.cpp").write_bytes(b"int untracked = 0;\n")
            with mock.patch.object(site_common, "REPO_ROOT", root), mock.patch.object(
                site_common, "tracked_paths", lambda: frozenset({"Source/tracked.cpp"})
            ):
                found = site_common.tracked_files(root / "Source", {".cpp"})
        self.assertEqual(["tracked.cpp"], [path.name for path in found])

    def test_execution_metrics_come_from_a_ctest_report(self) -> None:
        with tempfile.TemporaryDirectory(prefix="ctest-junit-") as temporary:
            report = Path(temporary) / "ctest-junit.xml"
            report.write_text(
                "<testsuite>"
                "<testcase name='a'/>"
                "<testcase name='b'><failure/></testcase>"
                "<testcase name='c'><skipped/></testcase>"
                "</testsuite>",
                encoding="utf-8",
            )
            summary = site_generate.ctest_summary(report)
        self.assertEqual({"executed": 3, "failed": 1, "skipped": 1}, summary)

    def test_ctest_report_with_a_doctype_is_refused(self) -> None:
        with tempfile.TemporaryDirectory(prefix="ctest-junit-") as temporary:
            report = Path(temporary) / "ctest-junit.xml"
            report.write_text(
                "<!DOCTYPE testsuite><testsuite><testcase name='a'/></testsuite>",
                encoding="utf-8",
            )
            with self.assertRaisesRegex(site_common.SiteDataError, "doctype"):
                site_generate.ctest_summary(report)

    def test_empty_ctest_report_is_not_a_pass(self) -> None:
        with tempfile.TemporaryDirectory(prefix="ctest-junit-") as temporary:
            report = Path(temporary) / "ctest-junit.xml"
            report.write_text("<testsuite/>", encoding="utf-8")
            with self.assertRaisesRegex(site_common.SiteDataError, "no test cases"):
                site_generate.ctest_summary(report)


class GeneratedNewlineDeterminismTests(unittest.TestCase):
    def test_flowchart_generator_writes_lf_on_every_host(self) -> None:
        # Text-mode writes translate "\n" to CRLF on Windows, so a Windows regeneration would differ from the
        # tracked LF page byte-for-byte and the currentness check would report it stale.
        with tempfile.TemporaryDirectory(prefix="flowchart-newlines-") as tmp:
            output = Path(tmp) / "flowchart.md"
            subprocess.run(
                [
                    sys.executable,
                    str(REPO_ROOT / "docs" / "generate-flowchart-content.py"),
                    "--output",
                    str(output),
                    "--project-root",
                    str(REPO_ROOT),
                    "--headers",
                    "1",
                    "--sources",
                    "1",
                ],
                check=True,
                capture_output=True,
            )
            content = output.read_bytes()
        self.assertIn(b"\n", content)
        self.assertNotIn(b"\r", content)


if __name__ == "__main__":
    unittest.main()
