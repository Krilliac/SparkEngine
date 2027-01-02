#!/usr/bin/env python3
"""Hostile regression tests for the PLT-200 platform certification validator.

The baseline every mutation test starts from is a bundle that really exists on
disk: two canonical stable-v1 rows, every declared artifact and dependency file
written and hashed, the attestation recomputed from the measured digests, and
the chronology checkout < probe start < probe end < collectedAt < now.  A test
that merely asserted "some error" would pass for the wrong reason -- which is
exactly how the previous suite stayed green against a wholly fabricated record
-- so every rejection test asserts the specific message its defence produces.

`unittest`, not pytest: no workflow in this repository installs pytest, and
`.github/workflows/publish-wiki.yml` runs
`python3 -m unittest discover -s Tests/Tools -p 'test_*.py'` over this
directory, so a pytest-only suite is a silent CI break.

Cross-platform: the import path uses 'Tools' (capital T) to match the tracked
directory name on case-sensitive filesystems.
"""

from __future__ import annotations

import argparse
import copy
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from datetime import datetime, timedelta, timezone
from pathlib import Path
from typing import Any, Callable
from unittest.mock import patch

REPO_ROOT = Path(__file__).resolve().parents[2]
CERT_DIR = REPO_ROOT / "Tools" / "platform-cert"
sys.path.insert(0, str(CERT_DIR))

import bundle_verify  # noqa: E402
import collect_evidence as collector  # noqa: E402
import dependency_authority as da  # noqa: E402
import pe_imports  # noqa: E402
import safe_fs  # noqa: E402
import validate_certification as vc  # noqa: E402
from schema_validator import CompiledSchema, SchemaError  # noqa: E402

# ── Deterministic clock ────────────────────────────────────────────────────
NOW = datetime(2026, 8, 28, 12, 0, 0, tzinfo=timezone.utc)
CHECKOUT = NOW - timedelta(hours=3)
PROBE_START = CHECKOUT + timedelta(minutes=1)
PROBE_END = PROBE_START + timedelta(seconds=5)
COLLECTED = PROBE_END + timedelta(minutes=1)

COMMIT = "a1b2c3d4e5f60718293a4b5c6d7e8f9012345678"
OTHER_COMMIT = "f" * 40
D3D11_ID = "win11-x64-msvc143-d3d11"
NULLRHI_ID = "win11-x64-msvc143-nullrhi"

REPOSITORY = "SparkEngineTeam/SparkEngine"
WORKFLOW = "Build SparkEngine"
RUN_ID = "1234567890"
RUN_ATTEMPT = 1
JOB_ID = "windows-certification"
IDENTITY = f"https://github.com/{REPOSITORY}/actions/runs/{RUN_ID}/attempts/1"

NULLRHI_CATEGORIES = vc.ALL_PROBE_CATEGORIES - {"renderer", "content", "input", "audio"}


# ── Synthetic PE32+ images ─────────────────────────────────────────────────
PE_OPTIONAL_HEADER_BYTES = 240
PE_SECTION_RVA = 0x1000
PE_SECTION_FILE_OFFSET = 0x200
PE_IMAGE_BASE = 0x140000000


def build_pe(
    imports: list[str] | tuple[str, ...] = (),
    delay_imports: list[str] | tuple[str, ...] = (),
    *,
    machine: int = 0x8664,
    magic: int = 0x20B,
) -> bytes:
    """A minimal, loader-shaped PE32+ image with one .idata section.

    The section holds the import descriptors, then the delay-import
    descriptors (RVA-based), then the NUL-terminated DLL names they point at.
    """
    import_table = (len(imports) + 1) * 20 if imports else 0
    delay_table = (len(delay_imports) + 1) * 32 if delay_imports else 0
    names = bytearray()
    name_rvas: list[int] = []
    for name in list(imports) + list(delay_imports):
        name_rvas.append(PE_SECTION_RVA + import_table + delay_table + len(names))
        names += name.encode("ascii") + b"\x00"

    section = bytearray()
    for index in range(len(imports)):
        section += struct.pack("<IIIII", 0, 0, 0, name_rvas[index], 0)
    if imports:
        section += bytes(20)
    for index in range(len(delay_imports)):
        section += struct.pack("<8I", 1, name_rvas[len(imports) + index], 0, 0, 0, 0, 0, 0)
    if delay_imports:
        section += bytes(32)
    section += names
    raw_size = max(0x200, (len(section) + 0x1FF) & ~0x1FF)
    section += bytes(raw_size - len(section))

    optional = bytearray(PE_OPTIONAL_HEADER_BYTES)
    struct.pack_into("<H", optional, 0, magic)
    struct.pack_into("<Q", optional, 24, PE_IMAGE_BASE)
    struct.pack_into("<I", optional, 108, 16)
    if imports:
        struct.pack_into("<II", optional, 112 + 8 * 1, PE_SECTION_RVA, import_table)
    if delay_imports:
        struct.pack_into("<II", optional, 112 + 8 * 13, PE_SECTION_RVA + import_table, delay_table)

    header = bytearray(64)
    header[0:2] = b"MZ"
    struct.pack_into("<I", header, 0x3C, 64)
    header += b"PE\x00\x00"
    header += struct.pack("<HHIIIHH", machine, 1, 0, 0, 0, PE_OPTIONAL_HEADER_BYTES, 0x22)
    header += optional
    header += struct.pack(
        "<8sIIIIIIHHI",
        b".idata",
        len(section),
        PE_SECTION_RVA,
        raw_size,
        PE_SECTION_FILE_OFFSET,
        0,
        0,
        0,
        0,
        0xC0000040,
    )
    header += bytes(PE_SECTION_FILE_OFFSET - len(header))
    return bytes(header) + bytes(section)


def pe_directory_offset(index: int) -> int:
    """File offset of data directory `index` in an image from build_pe."""
    return 64 + 4 + 20 + 112 + 8 * index


def iso(moment: datetime) -> str:
    return moment.astimezone(timezone.utc).strftime("%Y-%m-%dT%H:%M:%S") + "Z"


def trusted(**overrides: Any) -> vc.TrustedContext:
    fields: dict[str, Any] = {
        "commit_sha": COMMIT,
        "collector_type": "ci",
        "identity": IDENTITY,
        "repository": REPOSITORY,
        "workflow": WORKFLOW,
        "run_id": RUN_ID,
        "run_attempt": RUN_ATTEMPT,
        "job_id": JOB_ID,
    }
    fields.update(overrides)
    return vc.TrustedContext(**fields)


# ── Matrix fixture ─────────────────────────────────────────────────────────


def make_matrix() -> dict[str, Any]:
    return {
        "schemaVersion": 1,
        "profile": "stable-v1",
        "commitSha": COMMIT,
        "generatedAt": iso(NOW - timedelta(hours=4)),
        "rows": [
            {
                "id": D3D11_ID,
                "tier": "primary",
                "os": {"family": "windows", "version": "11", "build": "10.0.22631"},
                "arch": "x86_64",
                "compiler": {
                    "id": "msvc",
                    "version": "19.42.34435",
                    "toolset": "v143",
                    "windowsSdkVersion": "10.0.22621.0",
                },
                "gpu": {
                    "api": "d3d11",
                    "device": "NVIDIA GeForce RTX 5070 Ti",
                    "vendor": "nvidia",
                    "driverVersion": "576.40",
                    "featureLevel": "11.1",
                },
                "audio": {"api": "xaudio2", "version": "2.9"},
                "cpuFeatures": ["SSE4.2", "AVX2"],
                "evidenceRequired": sorted(vc.ALL_PROBE_CATEGORIES),
            },
            {
                "id": NULLRHI_ID,
                "tier": "supported",
                "os": {"family": "windows", "version": "11", "build": "10.0.22631"},
                "arch": "x86_64",
                "compiler": {
                    "id": "msvc",
                    "version": "19.42.34435",
                    "toolset": "v143",
                    "windowsSdkVersion": "10.0.22621.0",
                },
                "gpu": {
                    "api": "nullrhi",
                    "device": "NullRHIDevice",
                    "vendor": "none",
                    "driverVersion": "none",
                    "featureLevel": "null",
                },
                "audio": {"api": "none"},
                "cpuFeatures": ["SSE4.2", "AVX2"],
                "evidenceRequired": sorted(NULLRHI_CATEGORIES),
            },
        ],
    }


# ── The on-disk bundle every mutation test starts from ─────────────────────


class Bundle:
    """A real evidence bundle: files on disk, digests measured from them."""

    def __init__(self, root: Path, authority: da.Authority) -> None:
        self.root = root
        self.authority = authority
        self.evidence_dir = root / "evidence"
        self.artifact_root = root / "artifacts"
        self.evidence_dir.mkdir(parents=True, exist_ok=True)
        self.artifact_root.mkdir(parents=True, exist_ok=True)
        self.matrix = make_matrix()
        self.records: dict[str, dict[str, Any]] = {
            D3D11_ID: self._record(D3D11_ID, sorted(vc.ALL_PROBE_CATEGORIES)),
            NULLRHI_ID: self._record(NULLRHI_ID, sorted(NULLRHI_CATEGORIES)),
        }

    # -- construction ------------------------------------------------------

    def _write_artifact(self, row_id: str, relative: str, payload: bytes) -> dict[str, Any]:
        target = self.artifact_root / row_id / relative
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(payload)
        return {
            "path": relative,
            "sha256": hashlib.sha256(payload).hexdigest(),
            "sizeBytes": len(payload),
        }

    def _record(self, row_id: str, categories: list[str]) -> dict[str, Any]:
        host_gpu = (
            {
                "api": "d3d11",
                "device": "NVIDIA GeForce RTX 5070 Ti",
                "vendor": "nvidia",
                "driverVersion": "576.40",
                "featureLevel": "11.1",
            }
            if row_id == D3D11_ID
            else {
                "api": "nullrhi",
                "device": "NullRHIDevice",
                "vendor": "none",
                "driverVersion": "none",
                "featureLevel": "null",
            }
        )
        host_audio = (
            {"api": "xaudio2", "version": "2.9"} if row_id == D3D11_ID else {"api": "none"}
        )
        probes: dict[str, Any] = {}
        for category in categories:
            artifact = self._write_artifact(
                row_id,
                f"{category}.log",
                f"probe {category} for {row_id}\nexit 0\n".encode("utf-8"),
            )
            probes[category] = {
                "status": "pass",
                "durationMs": 5000,
                "exitCode": 0,
                "startedAt": iso(PROBE_START),
                "completedAt": iso(PROBE_END),
                "artifacts": [artifact],
            }
        if "dependency_closure" in probes:
            probes["dependency_closure"]["artifacts"].append(self._import_graph(row_id))

        closure = []
        for name, source in self._required_dependencies(row_id):
            entry = self.authority.lookup(name, source)
            version = entry.get("version") or self._pattern_sample(entry)
            artifact = self._write_artifact(
                row_id, f"deps/{name}", f"binary image of {name}\n".encode("utf-8")
            )
            closure.append(
                {
                    "name": name,
                    "version": version,
                    "source": source,
                    "path": artifact["path"],
                    "sha256": artifact["sha256"],
                    "sizeBytes": artifact["sizeBytes"],
                }
            )

        record = {
            "schemaVersion": 1,
            "rowId": row_id,
            "commitSha": COMMIT,
            "collectedAt": iso(COLLECTED),
            "collector": {
                "type": "ci",
                "identity": IDENTITY,
                "runId": RUN_ID,
                "provenance": {
                    "repository": REPOSITORY,
                    "workflow": WORKFLOW,
                    "runId": RUN_ID,
                    "runAttempt": RUN_ATTEMPT,
                    "jobId": JOB_ID,
                    "checkoutAt": iso(CHECKOUT),
                    "commitSha": COMMIT,
                },
                "attestation": {
                    "predicateType": vc.ATTESTATION_PREDICATE,
                    "bundleSha256": "",
                    "signedAt": iso(COLLECTED),
                },
            },
            "host": {
                "os": {
                    "family": "windows",
                    "version": "11",
                    "build": "10.0.22631",
                    "locale": "en-US",
                },
                "arch": "x86_64",
                "cpu": {
                    "model": "AMD Ryzen 9 9900X3D 12-Core Processor",
                    "features": ["SSE4.2", "AVX2"],
                },
                "ram": {"totalMb": 32768},
                "gpu": host_gpu,
                "audio": host_audio,
                "compiler": {
                    "id": "msvc",
                    "version": "19.42.34435",
                    "toolset": "v143",
                    "windowsSdkVersion": "10.0.22621.0",
                },
            },
            "probes": probes,
            "dependencyClosure": closure,
        }
        self.reseal(record)
        return record

    def _import_graph(self, row_id: str) -> dict[str, Any]:
        """Stage a synthetic package importing exactly the row's closure, and walk it."""
        package = self.root / "packages" / row_id
        package.mkdir(parents=True, exist_ok=True)
        required = [name for name, _source in self._required_dependencies(row_id)]
        delayed = [name for name in required if name == "d3dcompiler_47.dll"]
        direct = [name for name in required if name not in delayed]
        (package / "SparkEngine.exe").write_bytes(
            build_pe(direct + ["api-ms-win-crt-runtime-l1-1-0.dll"], delayed)
        )
        (package / "SparkGameFPS.dll").write_bytes(
            build_pe(["SparkEngine.exe", "vcruntime140.dll"])
        )
        graph = pe_imports.walk_package(
            package, self.authority, ["SparkEngine.exe", "SparkGameFPS.dll"]
        )
        payload = pe_imports.encode_graph(graph)
        digest = hashlib.sha256(payload).hexdigest()
        return self._write_artifact(
            row_id, f"dependency_closure/{digest}{pe_imports.GRAPH_SUFFIX}", payload
        )

    def _required_dependencies(self, row_id: str) -> list[tuple[str, str]]:
        return [
            (self.authority.by_identity[key]["name"], key[1])
            for key in self.authority.required_keys(row_id)
        ]

    @staticmethod
    def _pattern_sample(entry: dict[str, Any]) -> str:
        pattern = entry["versionPattern"]
        return "14.42.34438.0" if pattern.startswith("^14") else "10.0.22621.4391"

    def reseal(self, record: dict[str, Any]) -> None:
        """Recompute the attestation from what is actually on disk."""
        _errors, digest = bundle_verify.verify_bundle(
            record, artifact_root=self.artifact_root, row_id=record["rowId"]
        )
        record["collector"]["attestation"]["bundleSha256"] = digest or "0" * 64

    # -- use ---------------------------------------------------------------

    @property
    def primary(self) -> dict[str, Any]:
        return self.records[D3D11_ID]

    def write(self) -> None:
        for path in self.evidence_dir.glob("*.json"):
            path.unlink()
        for row_id, record in self.records.items():
            with open(self.evidence_dir / f"{row_id}.json", "w", encoding="utf-8") as f:
                json.dump(record, f, indent=2)
        with open(self.root / "matrix.json", "w", encoding="utf-8") as f:
            json.dump(self.matrix, f, indent=2)

    def validate(self, **overrides: Any) -> vc.ValidationResult:
        self.write()
        kwargs: dict[str, Any] = {
            "now": NOW,
            "artifact_root": self.artifact_root,
            "authority": self.authority,
            "trusted": trusted(),
        }
        kwargs.update(overrides)
        return vc.load_and_validate(
            self.root / "matrix.json", self.evidence_dir, **kwargs
        )


def _load_authority() -> da.Authority:
    document = json.loads(
        (REPO_ROOT / da.AUTHORITY_RELPATH).read_text(encoding="utf-8")
    )
    da.validate_authority_document(document)
    return da.Authority(document)


AUTHORITY = _load_authority()


def authority_with_images(images: dict[str, list[str]]) -> da.Authority:
    """The committed authority with reviewed imageNames added to thirdParty entries."""
    document = copy.deepcopy(AUTHORITY.document)
    for entry in document["thirdParty"]:
        if entry["name"] in images:
            entry["imageNames"] = images[entry["name"]]
    da.validate_authority_document(document)
    return da.Authority(document)


SDL2_AUTHORITY = authority_with_images({"SDL2": ["sdl2.dll"]})
SDL2_VERSION = SDL2_AUTHORITY.lookup("SDL2", "bundled")["version"]


class BundleTestCase(unittest.TestCase):
    """Base case owning one throwaway bundle per test."""

    def setUp(self) -> None:
        self.tmp = Path(tempfile.mkdtemp(prefix="plt200-"))
        self.addCleanup(shutil.rmtree, self.tmp, ignore_errors=True)
        self.bundle = Bundle(self.tmp, AUTHORITY)

    def assertCertified(self, result: vc.ValidationResult) -> None:
        self.assertEqual(result.errors, [], "expected a clean certification")
        self.assertTrue(result.fully_certified)

    def assertRejected(self, result: vc.ValidationResult, needle: str) -> None:
        joined = "\n".join(result.errors)
        self.assertTrue(result.errors, f"expected a rejection mentioning {needle!r}")
        self.assertIn(needle, joined)
        self.assertFalse(result.fully_certified)

    def rejectRecord(self, mutate: Callable[[dict[str, Any]], None], needle: str) -> None:
        mutate(self.bundle.primary)
        self.assertRejected(self.bundle.validate(), needle)

    def rejectMatrix(self, mutate: Callable[[dict[str, Any]], None], needle: str) -> None:
        mutate(self.bundle.matrix)
        self.assertRejected(self.bundle.validate(), needle)


# ═══════════════════════════════════════════════════════════════════════════
# The baseline must actually certify, or every rejection below is vacuous.
# ═══════════════════════════════════════════════════════════════════════════


class TestCertifiablePath(BundleTestCase):
    def test_measured_bundle_certifies(self) -> None:
        self.assertCertified(self.bundle.validate())

    def test_complete_bundle_without_trusted_context_cannot_certify(self) -> None:
        result = self.bundle.validate(trusted=None)
        self.assertRejected(result, "trusted context")

    def test_cross_validation_without_trusted_context_is_inspection_only(self) -> None:
        result = vc.cross_validate(
            self.bundle.matrix,
            self.bundle.records,
            now=NOW,
            artifact_root=self.bundle.artifact_root,
            authority=AUTHORITY,
        )
        self.assertEqual(result.errors, [])
        self.assertEqual(result.rows_certified, 2)
        self.assertFalse(result.fully_certified)

    def test_both_canonical_rows_are_certified(self) -> None:
        result = self.bundle.validate()
        self.assertEqual(result.rows_checked, 2)
        self.assertEqual(result.rows_certified, 2)
        self.assertEqual(result.rows_failed, 0)

    def test_summary_reports_pass(self) -> None:
        self.assertIn("PASS", self.bundle.validate().summary())


# ═══════════════════════════════════════════════════════════════════════════
# The exact probe the audit reproduced.
# ═══════════════════════════════════════════════════════════════════════════


class TestReproducedFalseGreen(unittest.TestCase):
    """The precise bypass that certified 3e461c3e, asserted closed.

    Fabricated collector, fabricated dependency closure, an artifact that does
    not exist, and a NaN age bound applied to 200-hour-old evidence.
    """

    def setUp(self) -> None:
        self.tmp = Path(tempfile.mkdtemp(prefix="plt200-probe-"))
        self.addCleanup(shutil.rmtree, self.tmp, ignore_errors=True)
        self.collected = NOW - timedelta(hours=200)
        self.evidence = {
            "schemaVersion": 1,
            "rowId": D3D11_ID,
            "commitSha": COMMIT,
            "collectedAt": iso(self.collected),
            "collector": {"type": "manual", "identity": "totally-not-a-real-operator"},
            "host": {
                "os": {
                    "family": "windows",
                    "version": "11",
                    "build": "10.0.22631",
                    "locale": "en-US",
                },
                "arch": "x86_64",
                "cpu": {"model": "Fabricated CPU", "features": ["SSE4.2", "AVX2"]},
                "ram": {"totalMb": 32768},
                "gpu": {
                    "api": "d3d11",
                    "device": "NVIDIA GeForce RTX 5070 Ti",
                    "vendor": "nvidia",
                    "driverVersion": "576.40",
                    "featureLevel": "11.1",
                },
                "audio": {"api": "xaudio2"},
                "compiler": {"id": "msvc", "version": "19.42.34435", "toolset": "v143"},
            },
            "probes": {
                category: {
                    "status": "pass",
                    "durationMs": 1234,
                    "artifacts": [
                        {
                            "path": "nowhere/does-not-exist.log",
                            "sha256": "c" * 64,
                            "sizeBytes": 999,
                        }
                    ],
                }
                for category in sorted(vc.ALL_PROBE_CATEGORIES)
            },
            "dependencyClosure": [
                {"name": "TotallyFabricatedLib", "version": "9.9.9", "source": "bundled"},
                {"name": "AlsoNotReal.dll", "version": "1.0", "source": "system"},
            ],
        }

    def test_fabricated_record_is_rejected_by_validate_evidence(self) -> None:
        errors = vc.validate_evidence(self.evidence, now=NOW)
        self.assertTrue(errors)
        joined = "\n".join(errors)
        self.assertIn("provenance", joined)
        self.assertIn("attestation", joined)

    def test_fabricated_dependency_closure_is_rejected(self) -> None:
        errors = bundle_verify.check_dependency_closure(
            D3D11_ID, self.evidence["dependencyClosure"], AUTHORITY
        )
        joined = "\n".join(errors)
        self.assertIn("is not in the dependency authority", joined)

    def test_nan_age_bound_cannot_certify_two_hundred_hour_old_evidence(self) -> None:
        matrix = make_matrix()
        with self.assertRaises(vc.CertificationError) as ctx:
            vc.cross_validate(
                matrix,
                {D3D11_ID: self.evidence},
                max_age_hours=float("nan"),
                now=NOW,
            )
        self.assertIn("NaN", str(ctx.exception))

    def test_two_hundred_hour_old_evidence_fails_the_default_bound(self) -> None:
        age = (NOW - self.collected).total_seconds() / 3600
        self.assertGreater(age, vc.DEFAULT_MAX_AGE_HOURS)

    def test_missing_artifact_is_rejected_by_measurement(self) -> None:
        errors, digest = bundle_verify.verify_bundle(
            self.evidence, artifact_root=self.tmp, row_id=D3D11_ID
        )
        self.assertIsNone(digest)
        self.assertTrue(errors)


# ═══════════════════════════════════════════════════════════════════════════
# Age bounds.
# ═══════════════════════════════════════════════════════════════════════════


class TestMaxAgeBound(unittest.TestCase):
    def _refuse(self, value: Any, needle: str) -> None:
        with self.assertRaises(vc.CertificationError) as ctx:
            vc.validate_max_age_hours(value)
        self.assertIn(needle, str(ctx.exception))

    def test_nan_is_refused(self) -> None:
        self._refuse(float("nan"), "NaN")

    def test_positive_infinity_is_refused(self) -> None:
        self._refuse(float("inf"), "finite")

    def test_negative_infinity_is_refused(self) -> None:
        self._refuse(float("-inf"), "finite")

    def test_zero_is_refused(self) -> None:
        self._refuse(0, "greater than zero")

    def test_negative_is_refused(self) -> None:
        self._refuse(-1.0, "greater than zero")

    def test_true_is_refused(self) -> None:
        self._refuse(True, "boolean")

    def test_false_is_refused(self) -> None:
        self._refuse(False, "boolean")

    def test_string_is_refused(self) -> None:
        self._refuse("168", "string")

    def test_none_is_refused(self) -> None:
        self._refuse(None, "NoneType")

    def test_absurdly_large_is_refused(self) -> None:
        self._refuse(1e9, "exceeds the maximum")

    def test_sub_second_is_refused(self) -> None:
        self._refuse(1e-9, "below the minimum")

    def test_ordinary_bound_is_accepted(self) -> None:
        self.assertEqual(vc.validate_max_age_hours(168), 168.0)

    def test_cli_rejects_nan_text(self) -> None:
        with self.assertRaises(argparse.ArgumentTypeError):
            vc.cli_max_age_hours("nan")

    def test_cli_rejects_inf_text(self) -> None:
        with self.assertRaises(argparse.ArgumentTypeError):
            vc.cli_max_age_hours("inf")

    def test_cli_rejects_zero_text(self) -> None:
        with self.assertRaises(argparse.ArgumentTypeError):
            vc.cli_max_age_hours("0")

    def test_cli_rejects_non_numeric_text(self) -> None:
        with self.assertRaises(argparse.ArgumentTypeError):
            vc.cli_max_age_hours("soon")

    def test_cli_accepts_a_real_bound(self) -> None:
        self.assertEqual(vc.cli_max_age_hours("24"), 24.0)


class TestEvidenceAge(BundleTestCase):
    def test_evidence_within_the_bound_certifies(self) -> None:
        self.assertCertified(self.bundle.validate(max_age_hours=24))

    def test_evidence_older_than_the_bound_is_rejected(self) -> None:
        self.assertRejected(self.bundle.validate(max_age_hours=0.5), "old (max")

    def test_nan_bound_raises_rather_than_certifying(self) -> None:
        with self.assertRaises(vc.CertificationError):
            self.bundle.validate(max_age_hours=float("nan"))

    def test_stale_before_threshold_is_honoured(self) -> None:
        self.rejectRecord(
            lambda r: r.__setitem__("staleBefore", iso(COLLECTED + timedelta(minutes=1))),
            "staleBefore",
        )


# ═══════════════════════════════════════════════════════════════════════════
# Artifacts are measured, never believed.
# ═══════════════════════════════════════════════════════════════════════════


class TestArtifactsAreMeasured(BundleTestCase):
    def test_artifact_naming_a_missing_file_is_rejected(self) -> None:
        def mutate(record: dict[str, Any]) -> None:
            record["probes"]["launch"]["artifacts"] = [
                {"path": "missing.bin", "sha256": "b" * 64, "sizeBytes": 12345}
            ]
            self.bundle.reseal(record)

        self.rejectRecord(mutate, "does not exist")

    def test_invented_digest_is_rejected(self) -> None:
        self.rejectRecord(
            lambda r: r["probes"]["launch"]["artifacts"][0].__setitem__("sha256", "c" * 64),
            "measured",
        )

    def test_invented_size_is_rejected(self) -> None:
        self.rejectRecord(
            lambda r: r["probes"]["launch"]["artifacts"][0].__setitem__("sizeBytes", 999999),
            "sizeBytes: declared",
        )

    def test_file_mutated_after_declaration_is_rejected(self) -> None:
        self.bundle.write()
        (self.bundle.artifact_root / D3D11_ID / "launch.log").write_bytes(b"TAMPERED\n")
        self.assertRejected(self.bundle.validate(), "measured")

    def test_undeclared_file_in_the_bundle_is_rejected(self) -> None:
        self.bundle.write()
        (self.bundle.artifact_root / D3D11_ID / "smuggled.log").write_bytes(b"hi\n")
        self.assertRejected(self.bundle.validate(), "undeclared file")

    def test_attestation_must_match_the_measured_bundle(self) -> None:
        self.rejectRecord(
            lambda r: r["collector"]["attestation"].__setitem__("bundleSha256", "d" * 64),
            "does not match the measured bundle digest",
        )

    def test_unrecognised_attestation_predicate_is_rejected(self) -> None:
        self.rejectRecord(
            lambda r: r["collector"]["attestation"].__setitem__(
                "predicateType", "https://example.invalid/made-up/v1"
            ),
            "is not the recognised predicate",
        )

    def test_missing_artifact_root_is_rejected(self) -> None:
        self.assertRejected(
            self.bundle.validate(artifact_root=self.tmp / "absent"),
            "artifact root is unusable",
        )

    def test_no_artifact_root_at_all_is_rejected(self) -> None:
        self.assertRejected(
            self.bundle.validate(artifact_root=None), "No artifact root supplied"
        )

    def test_bundle_digest_is_order_independent(self) -> None:
        pairs = [("b.log", "1" * 64), ("a.log", "2" * 64)]
        self.assertEqual(
            bundle_verify.bundle_digest(pairs),
            bundle_verify.bundle_digest(list(reversed(pairs))),
        )

    def test_bundle_digest_changes_with_content(self) -> None:
        self.assertNotEqual(
            bundle_verify.bundle_digest([("a.log", "1" * 64)]),
            bundle_verify.bundle_digest([("a.log", "2" * 64)]),
        )


# ═══════════════════════════════════════════════════════════════════════════
# Path confinement.
# ═══════════════════════════════════════════════════════════════════════════


class TestPathConfinement(BundleTestCase):
    def _reject_path(self, declared: str, needle: str = "") -> None:
        def mutate(record: dict[str, Any]) -> None:
            record["probes"]["launch"]["artifacts"] = [
                {"path": declared, "sha256": "b" * 64, "sizeBytes": 1}
            ]
            self.bundle.reseal(record)

        mutate(self.bundle.primary)
        result = self.bundle.validate()
        self.assertTrue(result.errors, f"{declared!r} was not rejected")
        self.assertFalse(result.fully_certified)
        if needle:
            self.assertIn(needle, "\n".join(result.errors))

    def test_traversal_is_rejected(self) -> None:
        self._reject_path("../escape.log", "relative path component")

    def test_deep_traversal_is_rejected(self) -> None:
        self._reject_path("a/../../escape.log", "relative path component")

    def test_absolute_posix_path_is_rejected(self) -> None:
        self._reject_path("/etc/passwd", "absolute path")

    def test_drive_letter_path_is_rejected(self) -> None:
        self._reject_path("C:/Windows/win.ini", "drive-letter")

    def test_backslash_path_is_rejected(self) -> None:
        self._reject_path("sub\\file.log", "illegal character")

    def test_unc_path_is_rejected(self) -> None:
        self._reject_path("\\\\server\\share\\file.log", "absolute path")

    def test_reserved_device_name_is_rejected(self) -> None:
        self._reject_path("nul", "reserved Windows device name")

    def test_reserved_device_name_with_extension_is_rejected(self) -> None:
        self._reject_path("com1.log", "reserved Windows device name")

    def test_trailing_dot_alias_is_rejected(self) -> None:
        self._reject_path("launch.log.", "trailing dot or space")

    def test_trailing_space_alias_is_rejected(self) -> None:
        self._reject_path("launch.log ", "trailing dot or space")

    def test_doubled_separator_alias_is_rejected(self) -> None:
        self._reject_path("sub//launch.log", "empty path component")

    def test_dot_component_alias_is_rejected(self) -> None:
        self._reject_path("./launch.log", "relative path component")

    def test_interior_dot_component_alias_is_rejected(self) -> None:
        self._reject_path("sub/./launch.log", "relative path component")

    def test_case_colliding_artifacts_are_rejected(self) -> None:
        def mutate(record: dict[str, Any]) -> None:
            record["probes"]["launch"]["artifacts"].append(
                {
                    "path": "LAUNCH.LOG",
                    "sha256": record["probes"]["launch"]["artifacts"][0]["sha256"],
                    "sizeBytes": record["probes"]["launch"]["artifacts"][0]["sizeBytes"],
                }
            )
            self.bundle.reseal(record)

        self.rejectRecord(mutate, "collides with")


# ═══════════════════════════════════════════════════════════════════════════
# A pass has to mean something.
# ═══════════════════════════════════════════════════════════════════════════


class TestPassMeansSomething(BundleTestCase):
    def test_nonzero_exit_code_cannot_pass(self) -> None:
        self.rejectRecord(
            lambda r: r["probes"]["launch"].__setitem__("exitCode", 1),
            "a pass requires exitCode 0",
        )

    def test_pass_without_exit_code_is_rejected(self) -> None:
        self.rejectRecord(
            lambda r: r["probes"]["launch"].pop("exitCode"), "a pass requires exitCode 0"
        )

    def test_zero_duration_pass_is_rejected(self) -> None:
        self.rejectRecord(
            lambda r: r["probes"]["launch"].__setitem__("durationMs", 0), "too low for a pass"
        )

    def test_pass_without_artifacts_is_rejected(self) -> None:
        def mutate(record: dict[str, Any]) -> None:
            record["probes"]["launch"]["artifacts"] = []
            self.bundle.reseal(record)

        self.rejectRecord(mutate, "requires at least one artifact")

    def test_pass_without_timestamps_is_rejected(self) -> None:
        def mutate(record: dict[str, Any]) -> None:
            record["probes"]["launch"].pop("startedAt")
            record["probes"]["launch"].pop("completedAt")

        self.rejectRecord(mutate, "missing or invalid timestamp")

    def test_completed_before_started_is_rejected(self) -> None:
        def mutate(record: dict[str, Any]) -> None:
            record["probes"]["launch"]["startedAt"] = iso(PROBE_END)
            record["probes"]["launch"]["completedAt"] = iso(PROBE_START)

        self.rejectRecord(mutate, "completedAt must be strictly after startedAt")

    def test_duration_disagreeing_with_wall_clock_is_rejected(self) -> None:
        self.rejectRecord(
            lambda r: r["probes"]["launch"].__setitem__("durationMs", 3600000),
            "disagrees with the",
        )

    def test_probe_running_before_checkout_is_rejected(self) -> None:
        early = CHECKOUT - timedelta(hours=5)

        def mutate(record: dict[str, Any]) -> None:
            record["probes"]["launch"]["startedAt"] = iso(early)
            record["probes"]["launch"]["completedAt"] = iso(early + timedelta(seconds=5))

        self.rejectRecord(mutate, "before the source was checked out")

    def test_probe_completing_after_collection_is_rejected(self) -> None:
        late = COLLECTED + timedelta(minutes=5)

        def mutate(record: dict[str, Any]) -> None:
            record["probes"]["launch"]["startedAt"] = iso(late)
            record["probes"]["launch"]["completedAt"] = iso(late + timedelta(seconds=5))

        self.rejectRecord(mutate, "after the record was collected")

    def test_failing_probe_blocks_certification(self) -> None:
        def mutate(record: dict[str, Any]) -> None:
            record["probes"]["launch"] = {
                "status": "fail",
                "durationMs": 10,
                "exitCode": 3,
                "detail": "renderer did not come up",
            }
            self.bundle.reseal(record)

        self.rejectRecord(mutate, "Probe launch status='fail'")

    def test_fail_with_exit_code_zero_is_contradictory(self) -> None:
        def mutate(record: dict[str, Any]) -> None:
            record["probes"]["launch"] = {
                "status": "fail",
                "durationMs": 10,
                "exitCode": 0,
            }
            self.bundle.reseal(record)

        self.rejectRecord(mutate, "cannot report exitCode 0")

    def test_skip_requires_a_reason(self) -> None:
        def mutate(record: dict[str, Any]) -> None:
            record["probes"]["launch"] = {"status": "skip", "durationMs": 10}
            self.bundle.reseal(record)

        self.rejectRecord(mutate, "requires skipReason")

    def test_skip_cannot_satisfy_a_required_category(self) -> None:
        def mutate(record: dict[str, Any]) -> None:
            record["probes"]["launch"] = {
                "status": "skip",
                "durationMs": 10,
                "skipReason": "no time",
            }
            self.bundle.reseal(record)

        self.rejectRecord(mutate, "Probe launch status='skip'")

    def test_skip_reason_on_a_pass_is_rejected(self) -> None:
        self.rejectRecord(
            lambda r: r["probes"]["launch"].__setitem__("skipReason", "why"),
            "only allowed when status is 'skip'",
        )

    def test_missing_required_probe_is_rejected(self) -> None:
        def mutate(record: dict[str, Any]) -> None:
            del record["probes"]["launch"]
            self.bundle.reseal(record)

        self.rejectRecord(mutate, "Missing required probe: launch")

    def test_error_status_blocks_certification(self) -> None:
        def mutate(record: dict[str, Any]) -> None:
            record["probes"]["launch"] = {
                "status": "error",
                "durationMs": 10,
                "detail": "could not run",
            }
            self.bundle.reseal(record)

        self.rejectRecord(mutate, "Probe launch status='error'")


# ═══════════════════════════════════════════════════════════════════════════
# Identity comes from outside the record.
# ═══════════════════════════════════════════════════════════════════════════


class TestRevisionAndIdentityBinding(BundleTestCase):
    def test_provenance_mismatch_diagnostics_omit_both_values(self) -> None:
        # These are generated fixtures, never reusable credentials.
        observed = "ghp_" + "A" * 40
        expected = "opaque-fixture-expected"
        for field, context_field in (("repository", "repository"),
                                     ("workflow", "workflow"), ("jobId", "job_id")):
            with self.subTest(field=field):
                original = self.bundle.primary["collector"]["provenance"][field]
                actual_value = f"fixture/{observed}" if field == "repository" else observed
                expected_value = f"fixture/{expected}" if field == "repository" else expected
                self.bundle.primary["collector"]["provenance"][field] = actual_value
                try:
                    result = self.bundle.validate(trusted=trusted(**{context_field: expected_value}))
                    self.assertNotIn(observed, result.summary())
                    self.assertNotIn(expected, result.summary())
                    self.assertRejected(result, f"collector.provenance.{field} is not the expected")
                    self.assertIn(D3D11_ID, result.summary())
                    self.assertIn("FAIL:", result.summary())
                finally:
                    self.bundle.primary["collector"]["provenance"][field] = original

    def test_matrix_commit_must_be_the_expected_revision(self) -> None:
        self.rejectMatrix(
            lambda m: m.__setitem__("commitSha", OTHER_COMMIT),
            "is not the commit under validation",
        )

    def test_evidence_commit_must_be_the_expected_revision(self) -> None:
        def mutate(record: dict[str, Any]) -> None:
            record["commitSha"] = OTHER_COMMIT
            record["collector"]["provenance"]["commitSha"] = OTHER_COMMIT

        self.rejectRecord(mutate, "is not the commit under validation")

    def test_provenance_commit_must_match_the_record(self) -> None:
        self.rejectRecord(
            lambda r: r["collector"]["provenance"].__setitem__("commitSha", OTHER_COMMIT),
            "is not the commit under validation",
        )

    def test_agreeing_but_unexpected_shas_do_not_certify(self) -> None:
        """Matrix and evidence agreeing with each other proves nothing."""

        def mutate(record: dict[str, Any]) -> None:
            record["commitSha"] = OTHER_COMMIT
            record["collector"]["provenance"]["commitSha"] = OTHER_COMMIT

        self.bundle.matrix["commitSha"] = OTHER_COMMIT
        for record in self.bundle.records.values():
            mutate(record)
        self.assertRejected(self.bundle.validate(), "is not the commit under validation")

    def test_collector_identity_must_be_the_trusted_one(self) -> None:
        self.rejectRecord(
            lambda r: r["collector"].__setitem__("identity", "someone-else-entirely"),
            "does not match the trusted identity",
        )

    def test_collector_type_must_be_the_trusted_one(self) -> None:
        self.rejectRecord(
            lambda r: r["collector"].__setitem__("type", "manual"),
            "is not the expected 'ci'",
        )

    def test_provenance_repository_must_be_the_trusted_one(self) -> None:
        self.rejectRecord(
            lambda r: r["collector"]["provenance"].__setitem__(
                "repository", "attacker/fork"
            ),
            "is not the expected",
        )

    def test_provenance_workflow_must_be_the_trusted_one(self) -> None:
        self.rejectRecord(
            lambda r: r["collector"]["provenance"].__setitem__("workflow", "Other"),
            "is not the expected",
        )

    def test_provenance_run_id_must_be_the_trusted_one(self) -> None:
        self.rejectRecord(
            lambda r: r["collector"]["provenance"].__setitem__("runId", "999"),
            "is not the expected",
        )

    def test_provenance_run_attempt_must_be_the_trusted_one(self) -> None:
        self.rejectRecord(
            lambda r: r["collector"]["provenance"].__setitem__("runAttempt", 7),
            "is not the expected",
        )

    def test_provenance_job_must_be_the_trusted_one(self) -> None:
        self.rejectRecord(
            lambda r: r["collector"]["provenance"].__setitem__("jobId", "some-other-job"),
            "is not the expected",
        )

    def test_top_level_run_id_must_agree_with_provenance(self) -> None:
        self.rejectRecord(
            lambda r: r["collector"].__setitem__("runId", "42"), "disagrees with"
        )

    def test_evidence_must_post_date_checkout(self) -> None:
        self.rejectRecord(
            lambda r: r["collector"]["provenance"].__setitem__(
                "checkoutAt", iso(COLLECTED + timedelta(minutes=1))
            ),
            "strictly after the source was checked out",
        )

    def test_attestation_cannot_predate_collection(self) -> None:
        self.rejectRecord(
            lambda r: r["collector"]["attestation"].__setitem__(
                "signedAt", iso(CHECKOUT)
            ),
            "cannot predate evidence collection",
        )

    def test_missing_provenance_is_rejected(self) -> None:
        self.rejectRecord(
            lambda r: r["collector"].pop("provenance"),
            "missing required property 'provenance'",
        )

    def test_missing_attestation_is_rejected(self) -> None:
        self.rejectRecord(
            lambda r: r["collector"].pop("attestation"),
            "missing required property 'attestation'",
        )

    def test_evidence_for_an_unknown_row_is_rejected(self) -> None:
        stray = copy.deepcopy(self.bundle.primary)
        stray["rowId"] = "sneaky-extra-row"
        self.bundle.records["sneaky-extra-row"] = stray
        self.assertRejected(self.bundle.validate(), "the support matrix does not declare")

    def test_record_filename_must_name_its_row(self) -> None:
        self.bundle.write()
        source = self.bundle.evidence_dir / f"{D3D11_ID}.json"
        source.rename(self.bundle.evidence_dir / "renamed.json")
        result = vc.load_and_validate(
            self.bundle.root / "matrix.json",
            self.bundle.evidence_dir,
            now=NOW,
            artifact_root=self.bundle.artifact_root,
            authority=AUTHORITY,
            trusted=trusted(),
        )
        self.assertRejected(result, "must live at <rowId>.json")


class TestTrustedContext(unittest.TestCase):
    def test_short_commit_is_refused(self) -> None:
        with self.assertRaises(vc.CertificationError) as ctx:
            trusted(commit_sha="abc123")
        self.assertIn("40 lowercase hex", str(ctx.exception))

    def test_uppercase_commit_is_refused(self) -> None:
        with self.assertRaises(vc.CertificationError):
            trusted(commit_sha=COMMIT.upper())

    def test_commit_with_trailing_newline_is_refused(self) -> None:
        with self.assertRaises(vc.CertificationError):
            trusted(commit_sha=COMMIT + "\n")

    def test_all_zero_commit_is_refused(self) -> None:
        with self.assertRaises(vc.CertificationError) as ctx:
            trusted(commit_sha="0" * 40)
        self.assertIn("placeholder", str(ctx.exception))

    def test_blank_identity_is_refused(self) -> None:
        with self.assertRaises(vc.CertificationError):
            trusted(identity="")

    def test_short_identity_is_refused(self) -> None:
        with self.assertRaises(vc.CertificationError):
            trusted(identity="me")

    def test_ci_without_repository_is_refused(self) -> None:
        with self.assertRaises(vc.CertificationError) as ctx:
            trusted(repository=None)
        self.assertIn("--expect-repository", str(ctx.exception))

    def test_malformed_repository_is_refused(self) -> None:
        with self.assertRaises(vc.CertificationError):
            trusted(repository="not-a-repo")

    def test_non_numeric_run_id_is_refused(self) -> None:
        with self.assertRaises(vc.CertificationError):
            trusted(run_id="abc")

    def test_zero_run_attempt_is_refused(self) -> None:
        with self.assertRaises(vc.CertificationError):
            trusted(run_attempt=0)

    def test_boolean_run_attempt_is_refused(self) -> None:
        with self.assertRaises(vc.CertificationError):
            trusted(run_attempt=True)

    def test_manual_collector_must_not_supply_ci_fields(self) -> None:
        with self.assertRaises(vc.CertificationError) as ctx:
            trusted(collector_type="manual")
        self.assertIn("must not supply", str(ctx.exception))

    def test_manual_collector_is_constructible_without_ci_fields(self) -> None:
        context = vc.TrustedContext(
            commit_sha=COMMIT, collector_type="manual", identity="operator-nathan"
        )
        self.assertEqual(context.collector_type, "manual")

    def test_github_env_requires_every_variable(self) -> None:
        with self.assertRaises(vc.CertificationError) as ctx:
            vc.TrustedContext.from_github_env({"GITHUB_SHA": COMMIT})
        self.assertIn("missing", str(ctx.exception))

    def test_github_env_builds_a_ci_context(self) -> None:
        context = vc.TrustedContext.from_github_env(
            {
                "GITHUB_SHA": COMMIT,
                "GITHUB_REPOSITORY": REPOSITORY,
                "GITHUB_WORKFLOW": WORKFLOW,
                "GITHUB_RUN_ID": RUN_ID,
                "GITHUB_RUN_ATTEMPT": "1",
                "GITHUB_JOB": JOB_ID,
            }
        )
        self.assertEqual(context.collector_type, "ci")
        self.assertIn(RUN_ID, context.identity)


# ═══════════════════════════════════════════════════════════════════════════
# Host binding: the row describes the machine that actually ran.
# ═══════════════════════════════════════════════════════════════════════════


class TestHostBinding(BundleTestCase):
    def test_os_build_mismatch_is_rejected(self) -> None:
        self.rejectRecord(
            lambda r: r["host"]["os"].__setitem__("build", "10.0.19045"),
            "OS build mismatch",
        )

    def test_os_version_mismatch_is_rejected(self) -> None:
        self.rejectRecord(
            lambda r: r["host"]["os"].__setitem__("version", "10"), "OS version mismatch"
        )

    def test_arch_mismatch_is_rejected(self) -> None:
        self.rejectRecord(
            lambda r: r["host"].__setitem__("arch", "aarch64"), "Arch mismatch"
        )

    def test_compiler_version_mismatch_is_rejected(self) -> None:
        self.rejectRecord(
            lambda r: r["host"]["compiler"].__setitem__("version", "19.30.30709"),
            "Compiler version mismatch",
        )

    def test_toolset_mismatch_is_rejected(self) -> None:
        self.rejectRecord(
            lambda r: r["host"]["compiler"].__setitem__("toolset", "v142"),
            "Compiler toolset mismatch",
        )

    def test_host_toolset_inconsistent_with_its_compiler_is_rejected(self) -> None:
        self.rejectRecord(
            lambda r: r["host"]["compiler"].__setitem__("toolset", "v145"),
            "Evidence host: compiler 19.42.34435 is toolset v143, but 'v145' is declared",
        )

    def test_windows_sdk_mismatch_is_rejected(self) -> None:
        self.rejectRecord(
            lambda r: r["host"]["compiler"].__setitem__(
                "windowsSdkVersion", "10.0.19041.0"
            ),
            "Compiler windowsSdkVersion mismatch",
        )

    def test_missing_windows_sdk_on_a_windows_host_is_rejected(self) -> None:
        self.rejectRecord(
            lambda r: r["host"]["compiler"].pop("windowsSdkVersion"),
            "windowsSdkVersion is required on Windows hosts",
        )

    def test_gpu_device_mismatch_is_rejected(self) -> None:
        self.rejectRecord(
            lambda r: r["host"]["gpu"].__setitem__("device", "Intel UHD 770"),
            "GPU device mismatch",
        )

    def test_gpu_driver_mismatch_is_rejected(self) -> None:
        self.rejectRecord(
            lambda r: r["host"]["gpu"].__setitem__("driverVersion", "999.99"),
            "GPU driverVersion mismatch",
        )

    def test_gpu_vendor_mismatch_is_rejected(self) -> None:
        self.rejectRecord(
            lambda r: r["host"]["gpu"].__setitem__("vendor", "amd"), "GPU vendor mismatch"
        )

    def test_feature_level_mismatch_is_rejected(self) -> None:
        self.rejectRecord(
            lambda r: r["host"]["gpu"].__setitem__("featureLevel", "12.0"),
            "GPU featureLevel mismatch",
        )

    def test_audio_api_mismatch_is_rejected(self) -> None:
        self.rejectRecord(
            lambda r: r["host"]["audio"].__setitem__("api", "openal"), "Audio api mismatch"
        )

    def test_audio_version_mismatch_is_rejected(self) -> None:
        self.rejectRecord(
            lambda r: r["host"]["audio"].__setitem__("version", "2.7"),
            "Audio version mismatch",
        )

    def test_missing_cpu_feature_is_rejected(self) -> None:
        self.rejectRecord(
            lambda r: r["host"]["cpu"].__setitem__("features", ["SSE4.2"]),
            "missing required CPU features",
        )

    def test_empty_cpu_feature_list_is_rejected(self) -> None:
        self.rejectRecord(
            lambda r: r["host"]["cpu"].__setitem__("features", []),
            "at least one feature",
        )

    def test_duplicate_cpu_features_are_rejected(self) -> None:
        self.rejectRecord(
            lambda r: r["host"]["cpu"].__setitem__("features", ["AVX2", "AVX2", "SSE4.2"]),
            "contains duplicates",
        )

    def test_nullrhi_host_claiming_a_vendor_is_rejected(self) -> None:
        record = self.bundle.records[NULLRHI_ID]
        record["host"]["gpu"]["vendor"] = "nvidia"
        self.assertRejected(self.bundle.validate(), "cannot report a hardware vendor")

    def test_hardware_api_claiming_no_vendor_is_rejected(self) -> None:
        self.rejectRecord(
            lambda r: r["host"]["gpu"].__setitem__("vendor", "none"),
            "cannot report vendor 'none'",
        )


# ═══════════════════════════════════════════════════════════════════════════
# Canonical profile freeze.
# ═══════════════════════════════════════════════════════════════════════════


class TestCanonicalProfileFreeze(BundleTestCase):
    def test_wrong_os_family_is_rejected(self) -> None:
        self.rejectMatrix(
            lambda m: m["rows"][0]["os"].update(family="linux"), "os.family must be"
        )

    def test_wrong_os_version_is_rejected(self) -> None:
        self.rejectMatrix(
            lambda m: m["rows"][0]["os"].update(version="10"), "os.version="
        )

    def test_non_windows_build_number_is_rejected(self) -> None:
        self.rejectMatrix(
            lambda m: m["rows"][0]["os"].update(build="6.8.0-41"), "os.build="
        )

    def test_wrong_arch_is_rejected(self) -> None:
        self.rejectMatrix(lambda m: m["rows"][0].update(arch="aarch64"), "arch must be")

    def test_wrong_compiler_id_is_rejected(self) -> None:
        self.rejectMatrix(
            lambda m: m["rows"][0]["compiler"].update(id="clang"), "compiler.id must be"
        )

    def test_wrong_toolset_is_rejected(self) -> None:
        self.rejectMatrix(
            lambda m: m["rows"][0]["compiler"].update(toolset="v142"),
            "compiler.toolset must be",
        )

    def test_compiler_version_from_another_toolset_family_is_rejected(self) -> None:
        self.rejectMatrix(
            lambda m: m["rows"][0]["compiler"].update(version="19.50.35717"),
            "compiler 19.50.35717 is toolset v145, but 'v143' is declared",
        )

    def test_out_of_family_compiler_version_is_rejected(self) -> None:
        self.rejectMatrix(
            lambda m: m["rows"][0]["compiler"].update(version="13.2.0"),
            "compiler.version=",
        )

    def test_missing_windows_sdk_version_is_rejected(self) -> None:
        self.rejectMatrix(
            lambda m: m["rows"][0]["compiler"].pop("windowsSdkVersion"),
            "compiler.windowsSdkVersion is required",
        )

    def test_malformed_windows_sdk_version_is_rejected(self) -> None:
        self.rejectMatrix(
            lambda m: m["rows"][0]["compiler"].update(windowsSdkVersion="latest"),
            "compiler.windowsSdkVersion=",
        )

    def test_wrong_gpu_api_is_rejected(self) -> None:
        self.rejectMatrix(
            lambda m: m["rows"][0]["gpu"].update(api="vulkan"), "gpu.api must be"
        )

    def test_gpu_vendor_outside_policy_is_rejected(self) -> None:
        self.rejectMatrix(
            lambda m: m["rows"][0]["gpu"].update(vendor="none"), "gpu.vendor must not be"
        )

    def test_malformed_driver_version_is_rejected(self) -> None:
        self.rejectMatrix(
            lambda m: m["rows"][0]["gpu"].update(driverVersion="latest"),
            "gpu.driverVersion=",
        )

    def test_unknown_feature_level_is_rejected(self) -> None:
        self.rejectMatrix(
            lambda m: m["rows"][0]["gpu"].update(featureLevel="4.6"), "gpu.featureLevel="
        )

    def test_wrong_audio_api_is_rejected(self) -> None:
        self.rejectMatrix(
            lambda m: m["rows"][0]["audio"].update(api="openal"), "audio.api must be"
        )

    def test_wrong_audio_version_is_rejected(self) -> None:
        self.rejectMatrix(
            lambda m: m["rows"][0]["audio"].update(version="1.23"), "audio.version="
        )

    def test_missing_audio_version_is_rejected(self) -> None:
        self.rejectMatrix(
            lambda m: m["rows"][0]["audio"].pop("version"), "audio.version is required"
        )

    def test_missing_cpu_features_are_rejected(self) -> None:
        self.rejectMatrix(
            lambda m: m["rows"][0].update(cpuFeatures=["SSE4.2"]), "cpuFeatures must include"
        )

    def test_nullrhi_row_must_stay_headless(self) -> None:
        self.rejectMatrix(
            lambda m: m["rows"][1]["gpu"].update(api="d3d11"), "gpu.api must be 'nullrhi'"
        )

    def test_nullrhi_row_must_not_claim_audio(self) -> None:
        self.rejectMatrix(
            lambda m: m["rows"][1]["audio"].update(api="xaudio2"), "audio.api must be 'none'"
        )

    def test_unknown_profile_is_rejected_by_default(self) -> None:
        self.rejectMatrix(
            lambda m: m.update(profile="totally-made-up"), "has no canonical definition"
        )

    def test_unknown_profile_is_accepted_only_when_asked_for(self) -> None:
        matrix = make_matrix()
        matrix["profile"] = "totally-made-up"
        self.assertEqual(
            vc.validate_matrix(matrix, now=NOW, allow_unknown_profile=True), []
        )

    def test_unknown_profile_cannot_certify_through_full_validation(self) -> None:
        self.bundle.matrix["profile"] = "totally-made-up"
        result = self.bundle.validate(allow_unknown_profile=True)
        self.assertRejected(result, "has no canonical definition")

    def test_dropping_a_canonical_row_is_rejected(self) -> None:
        self.rejectMatrix(
            lambda m: m.__setitem__("rows", m["rows"][:1]), "missing required row"
        )

    def test_downgrading_a_tier_is_rejected(self) -> None:
        self.rejectMatrix(
            lambda m: m["rows"][0].update(tier="experimental"), "tier must be 'primary'"
        )

    def test_extra_certifiable_row_is_rejected(self) -> None:
        def mutate(matrix: dict[str, Any]) -> None:
            extra = copy.deepcopy(matrix["rows"][0])
            extra["id"] = "sneaky-extra-row"
            matrix["rows"].append(extra)

        self.rejectMatrix(mutate, "unexpected certifiable row")

    def test_shrinking_the_required_evidence_set_is_rejected(self) -> None:
        self.rejectMatrix(
            lambda m: m["rows"][0].update(evidenceRequired=["build", "launch"]),
            "evidenceRequired diverges",
        )

    def test_duplicate_row_ids_are_rejected(self) -> None:
        def mutate(matrix: dict[str, Any]) -> None:
            matrix["rows"].append(copy.deepcopy(matrix["rows"][0]))

        self.rejectMatrix(mutate, "duplicate row id")

    def test_uppercase_row_id_is_rejected(self) -> None:
        def mutate(matrix: dict[str, Any]) -> None:
            clone = copy.deepcopy(matrix["rows"][0])
            clone["id"] = D3D11_ID.upper()
            matrix["rows"].append(clone)

        self.rejectMatrix(mutate, "does not match")


# ═══════════════════════════════════════════════════════════════════════════
# Dependency closure is matched against an authority outside the record.
# ═══════════════════════════════════════════════════════════════════════════


class TestDependencyBinding(BundleTestCase):
    def test_invented_dependency_is_rejected(self) -> None:
        def mutate(record: dict[str, Any]) -> None:
            entry = copy.deepcopy(record["dependencyClosure"][0])
            entry["name"] = "TotallyFabricatedLib"
            entry["source"] = "bundled"
            record["dependencyClosure"].append(entry)

        self.rejectRecord(mutate, "is not in the dependency authority")

    def test_wrong_version_for_a_known_dependency_is_rejected(self) -> None:
        self.rejectRecord(
            lambda r: r["dependencyClosure"][0].__setitem__("version", "0.0.0"),
            "does not match the authorised pattern",
        )

    def test_duplicate_dependency_identity_is_rejected(self) -> None:
        def mutate(record: dict[str, Any]) -> None:
            record["dependencyClosure"].append(
                copy.deepcopy(record["dependencyClosure"][0])
            )

        self.rejectRecord(mutate, "duplicate dependency")

    def test_case_aliased_dependency_name_is_rejected(self) -> None:
        def mutate(record: dict[str, Any]) -> None:
            clone = copy.deepcopy(record["dependencyClosure"][0])
            clone["name"] = clone["name"].upper()
            record["dependencyClosure"].append(clone)

        self.rejectRecord(mutate, "duplicate dependency")

    def test_same_name_from_two_sources_is_rejected(self) -> None:
        def mutate(record: dict[str, Any]) -> None:
            clone = copy.deepcopy(record["dependencyClosure"][0])
            clone["source"] = "sdk"
            record["dependencyClosure"].append(clone)

        self.rejectRecord(mutate, "declared from two sources")

    def test_dropping_a_required_dependency_is_rejected(self) -> None:
        def mutate(record: dict[str, Any]) -> None:
            record["dependencyClosure"] = record["dependencyClosure"][1:]
            self.bundle.reseal(record)

        self.rejectRecord(mutate, "which the dependency authority requires")

    def test_empty_dependency_closure_is_rejected(self) -> None:
        def mutate(record: dict[str, Any]) -> None:
            record["dependencyClosure"] = []
            self.bundle.reseal(record)

        self.rejectRecord(mutate, "dependencyClosure is empty")

    def test_missing_dependency_closure_is_rejected(self) -> None:
        def mutate(record: dict[str, Any]) -> None:
            record.pop("dependencyClosure")
            self.bundle.reseal(record)

        self.rejectRecord(mutate, "dependencyClosure must be a list")

    def test_dependency_digest_must_match_the_file(self) -> None:
        self.rejectRecord(
            lambda r: r["dependencyClosure"][0].__setitem__("sha256", "e" * 64),
            "measured",
        )

    def test_dependency_size_must_match_the_file(self) -> None:
        self.rejectRecord(
            lambda r: r["dependencyClosure"][0].__setitem__("sizeBytes", 424242),
            "sizeBytes: declared",
        )

    def test_no_authority_means_no_certification(self) -> None:
        self.assertRejected(
            self.bundle.validate(authority=None), "no dependency authority was loaded"
        )


class TestPeImportReader(unittest.TestCase):
    """The bounded PE32+ reader, on images built byte by byte in-test."""

    def test_plain_imports_are_read_and_normalised(self) -> None:
        parsed = pe_imports.parse_imports(build_pe(["KERNEL32.dll", "msvcp140.dll"]))
        self.assertEqual(parsed.machine, "amd64")
        self.assertEqual(parsed.imports, ("kernel32.dll", "msvcp140.dll"))
        self.assertEqual(parsed.delay_imports, ())

    def test_delay_imports_are_read(self) -> None:
        parsed = pe_imports.parse_imports(build_pe(["vcruntime140.dll"], ["D3DCompiler_47.dll"]))
        self.assertEqual(parsed.imports, ("vcruntime140.dll",))
        self.assertEqual(parsed.delay_imports, ("d3dcompiler_47.dll",))

    def test_an_image_without_imports_has_none(self) -> None:
        parsed = pe_imports.parse_imports(build_pe())
        self.assertEqual((parsed.imports, parsed.delay_imports), ((), ()))

    def test_an_extensionless_import_gets_the_loaders_dll_suffix(self) -> None:
        self.assertEqual(pe_imports.parse_imports(build_pe(["USER32"])).imports, ("user32.dll",))

    def test_api_set_names_are_recognised(self) -> None:
        self.assertTrue(pe_imports.is_api_set("API-MS-WIN-CRT-RUNTIME-L1-1-0.dll"))
        self.assertTrue(pe_imports.is_api_set("ext-ms-win-ntuser-window-l1-1-0.dll"))
        self.assertFalse(pe_imports.is_api_set("api-ms-win-crt-runtime-l1-1-0.exe"))
        self.assertFalse(pe_imports.is_api_set("kernel32.dll"))

    def assertMalformed(self, data: bytes, needle: str) -> None:
        with self.assertRaises(pe_imports.PEFormatError) as raised:
            pe_imports.parse_imports(data)
        self.assertIn(needle, str(raised.exception))

    def test_truncated_headers_are_refused(self) -> None:
        image = build_pe(["kernel32.dll"])
        self.assertMalformed(image[:0x160], "section table is truncated")
        self.assertMalformed(image[:0x100], "data directory at offset 0x100 is truncated")
        self.assertMalformed(image[:0x50], "COFF header at offset 0x44 is truncated")
        self.assertMalformed(image[:0x42], "missing PE signature")
        self.assertMalformed(image[:0x30], "missing DOS header")

    def test_an_rva_outside_every_section_is_refused(self) -> None:
        image = bytearray(build_pe(["kernel32.dll"]))
        struct.pack_into("<I", image, pe_directory_offset(1), 0x9000)
        self.assertMalformed(bytes(image), "is outside every section")

    def test_a_name_rva_outside_every_section_is_refused(self) -> None:
        image = bytearray(build_pe(["kernel32.dll"]))
        struct.pack_into("<I", image, PE_SECTION_FILE_OFFSET + 12, 0x7FFF0000)
        self.assertMalformed(bytes(image), "is outside every section")

    def test_a_section_past_the_end_of_the_file_is_refused(self) -> None:
        image = build_pe(["kernel32.dll"])
        self.assertMalformed(image[:-16], "raw data extends past the end of the image")

    def test_an_out_of_range_e_lfanew_is_refused(self) -> None:
        image = bytearray(build_pe(["kernel32.dll"]))
        struct.pack_into("<I", image, 0x3C, 0xFFFFFFF0)
        self.assertMalformed(bytes(image), "e_lfanew")

    def test_pe32_images_are_refused(self) -> None:
        self.assertMalformed(build_pe(["kernel32.dll"], magic=0x10B), "PE32 (32-bit)")

    def test_foreign_machines_are_refused(self) -> None:
        self.assertMalformed(build_pe(["kernel32.dll"], machine=0x14C), "unsupported machine")

    def test_an_oversized_section_count_is_refused(self) -> None:
        image = bytearray(build_pe(["kernel32.dll"]))
        struct.pack_into("<H", image, 64 + 4 + 2, 97)
        self.assertMalformed(bytes(image), "section count 97")

    def test_an_oversized_directory_count_is_refused(self) -> None:
        image = bytearray(build_pe(["kernel32.dll"]))
        struct.pack_into("<I", image, 64 + 4 + 20 + 108, 17)
        self.assertMalformed(bytes(image), "NumberOfRvaAndSizes 17")

    def test_a_sized_directory_without_an_address_is_refused(self) -> None:
        image = bytearray(build_pe(["kernel32.dll"]))
        struct.pack_into("<II", image, pe_directory_offset(1), 0, 40)
        self.assertMalformed(bytes(image), "has a size but no address")

    def test_too_many_descriptors_are_refused(self) -> None:
        names = ["kernel32.dll"] * (pe_imports.MAX_IMPORT_DESCRIPTORS + 1)
        self.assertMalformed(build_pe(names), "more than 4096 descriptors")

    def test_an_unterminated_name_is_refused(self) -> None:
        image = bytearray(build_pe(["kernel32.dll"]))
        start = PE_SECTION_FILE_OFFSET + 40
        image[start:] = b"A" * (len(image) - start)
        self.assertMalformed(bytes(image), "is unterminated")

    def test_a_path_in_an_import_name_is_refused(self) -> None:
        self.assertMalformed(build_pe(["..\\evil.dll"]), "path or control character")
        self.assertMalformed(build_pe(["C:evil.dll"]), "path or control character")


class PackageTestCase(unittest.TestCase):
    """A staged package on disk, walked against the committed authority."""

    def setUp(self) -> None:
        self.tmp = Path(tempfile.mkdtemp(prefix="plt200-pe-"))
        self.addCleanup(shutil.rmtree, self.tmp, ignore_errors=True)
        self.package = self.tmp / "package"
        self.package.mkdir()

    def stage(self, relative: str, image: bytes) -> None:
        target = self.package / relative
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(image)

    def walk(self, first_party: list[str] | None = None) -> dict[str, Any]:
        return pe_imports.walk_package(
            self.package, AUTHORITY, first_party or ["SparkEngine.exe"]
        )

    @staticmethod
    def closure(*entries: tuple[str, str]) -> list[dict[str, str]]:
        return [{"name": name, "version": "14.42.34438.0", "source": source} for name, source in entries]

    @staticmethod
    def resolution(graph: dict[str, Any], name: str) -> dict[str, Any]:
        return next(dep for dep in graph["dependencies"] if dep["name"] == name)


class TestPackageWalk(PackageTestCase):
    def test_imports_are_classified_by_where_they_resolve(self) -> None:
        self.stage(
            "SparkEngine.exe",
            build_pe(["msvcp140.dll", "API-MS-WIN-CRT-HEAP-L1-1-0.dll", "Helper.dll"], ["dxgi.dll"]),
        )
        self.stage("Helper.dll", build_pe(["vcruntime140.dll"]))
        graph = self.walk(["SparkEngine.exe", "Helper.dll"])

        self.assertEqual(self.resolution(graph, "helper.dll")["resolution"], "package")
        self.assertEqual(self.resolution(graph, "helper.dll")["packagePath"], "Helper.dll")
        self.assertEqual(self.resolution(graph, "api-ms-win-crt-heap-l1-1-0.dll")["resolution"], "api-set")
        self.assertEqual(self.resolution(graph, "dxgi.dll"), {
            "name": "dxgi.dll",
            "importedBy": ["SparkEngine.exe"],
            "resolution": "platform",
            "source": "system",
        })
        image = next(i for i in graph["images"] if i["path"] == "Helper.dll")
        self.assertEqual(image["sha256"], hashlib.sha256((self.package / "Helper.dll").read_bytes()).hexdigest())
        self.assertEqual(pe_imports.validate_graph(graph), graph)
        self.assertEqual(
            pe_imports.closure_errors(
                graph,
                self.closure(("msvcp140.dll", "vcredist"), ("vcruntime140.dll", "vcredist"), ("dxgi.dll", "system")),
                AUTHORITY,
            ),
            [],
        )

    def test_a_missing_dll_is_unresolved(self) -> None:
        self.stage("SparkEngine.exe", build_pe(["msvcp140.dll", "SparkMissing.dll"]))
        graph = self.walk()
        self.assertEqual(self.resolution(graph, "sparkmissing.dll")["resolution"], "unresolved")
        errors = pe_imports.closure_errors(graph, self.closure(("msvcp140.dll", "vcredist")), AUTHORITY)
        self.assertEqual(len(errors), 1)
        self.assertIn("'sparkmissing.dll' (imported by SparkEngine.exe) is neither in the package", errors[0])

    def test_an_undeclared_bundled_sdl2_import_is_rejected(self) -> None:
        self.stage("SparkEngine.exe", build_pe(["msvcp140.dll", "SDL2.dll"]))
        self.stage("SDL2.dll", build_pe())
        graph = self.walk()
        self.assertEqual(self.resolution(graph, "sdl2.dll")["resolution"], "package")
        self.assertEqual(
            pe_imports.closure_errors(graph, self.closure(("msvcp140.dll", "vcredist")), AUTHORITY),
            [
                "package-local 'sdl2.dll' (imported by SparkEngine.exe) is neither a first-party "
                "image nor a reviewed thirdParty imageNames entry of the dependency authority"
            ],
        )

    def test_a_declared_entry_nothing_imports_is_rejected(self) -> None:
        self.stage("SparkEngine.exe", build_pe(["msvcp140.dll"]))
        errors = pe_imports.closure_errors(
            self.walk(),
            self.closure(("msvcp140.dll", "vcredist"), ("vcruntime140_1.dll", "vcredist")),
            AUTHORITY,
        )
        self.assertEqual(
            errors,
            ["declared dependency 'vcruntime140_1.dll' is not imported by any image in the package"],
        )

    def test_a_platform_import_declared_from_the_wrong_source_is_rejected(self) -> None:
        self.stage("SparkEngine.exe", build_pe(["msvcp140.dll"]))
        errors = pe_imports.closure_errors(self.walk(), self.closure(("msvcp140.dll", "system")), AUTHORITY)
        self.assertIn("declared from 'system' but the authority resolves it from 'vcredist'", errors[0])

    def test_a_declared_api_set_is_rejected(self) -> None:
        self.stage("SparkEngine.exe", build_pe(["api-ms-win-crt-heap-l1-1-0.dll"]))
        errors = pe_imports.closure_errors(
            self.walk(), self.closure(("api-ms-win-crt-heap-l1-1-0.dll", "system")), AUTHORITY
        )
        self.assertEqual(
            errors,
            ["'api-ms-win-crt-heap-l1-1-0.dll' is an operating-system API set and must not be declared"],
        )

    def test_an_import_cycle_terminates_and_resolves_locally(self) -> None:
        self.stage("SparkEngine.exe", build_pe(["A.dll"]))
        self.stage("A.dll", build_pe(["B.dll", "msvcp140.dll"]))
        self.stage("B.dll", build_pe(["A.dll"]))
        graph = self.walk(["SparkEngine.exe", "A.dll", "B.dll"])
        self.assertEqual(self.resolution(graph, "a.dll")["importedBy"], ["B.dll", "SparkEngine.exe"])
        self.assertEqual(self.resolution(graph, "b.dll")["importedBy"], ["A.dll"])
        self.assertEqual(
            pe_imports.closure_errors(graph, self.closure(("msvcp140.dll", "vcredist")), AUTHORITY), []
        )

    def test_a_dll_outside_the_application_directory_is_not_package_local(self) -> None:
        self.stage("SparkEngine.exe", build_pe(["Plugin.dll"]))
        self.stage("plugins/Plugin.dll", build_pe(["msvcp140.dll"]))
        graph = self.walk()
        self.assertEqual(self.resolution(graph, "plugin.dll")["resolution"], "unresolved")
        self.assertIn("plugins/Plugin.dll", [image["path"] for image in graph["images"]])

    def test_a_first_party_image_missing_from_the_package_is_rejected(self) -> None:
        self.stage("SparkEngine.exe", build_pe(["msvcp140.dll"]))
        errors = pe_imports.closure_errors(
            self.walk(["SparkEngine.exe", "SparkGameFPS.dll"]),
            self.closure(("msvcp140.dll", "vcredist")),
            AUTHORITY,
        )
        self.assertEqual(errors, ["first-party image 'sparkgamefps.dll' is not in the package root"])

    def test_a_malformed_image_fails_the_walk_closed(self) -> None:
        self.stage("SparkEngine.exe", build_pe(["msvcp140.dll"]))
        self.stage("Broken.dll", build_pe(["msvcp140.dll"])[:0x160])
        with self.assertRaises(pe_imports.ClosureError) as raised:
            self.walk()
        self.assertIn("Broken.dll: section table is truncated", str(raised.exception))

    def test_a_package_without_an_executable_is_refused(self) -> None:
        self.stage("Only.dll", build_pe(["msvcp140.dll"]))
        with self.assertRaises(pe_imports.ClosureError) as raised:
            self.walk()
        self.assertIn("holds no executable image", str(raised.exception))

    def test_case_aliased_images_are_refused(self) -> None:
        # Probe the filesystem, not the OS: Windows and default macOS APFS both fold case.
        self.stage("case-probe", b"")
        if (self.package / "CASE-PROBE").exists():
            self.skipTest("case-insensitive filesystem cannot hold both names")
        (self.package / "case-probe").unlink()
        self.stage("SparkEngine.exe", build_pe(["msvcp140.dll"]))
        self.stage("helper.dll", build_pe())
        self.stage("HELPER.dll", build_pe())
        with self.assertRaises(pe_imports.ClosureError) as raised:
            self.walk()
        self.assertIn("same file name on Windows", str(raised.exception))

    def test_a_reclassified_import_is_caught_against_the_authority(self) -> None:
        self.stage("SparkEngine.exe", build_pe(["msvcp140.dll", "SDL2.dll"]))
        graph = self.walk()
        forged = self.resolution(graph, "sdl2.dll")
        forged["resolution"] = "platform"
        forged["source"] = "system"
        self.assertEqual(
            pe_imports.graph_authority_errors(graph, AUTHORITY),
            [
                "import graph classifies 'sdl2.dll' as 'platform', but the dependency "
                "authority makes it 'unresolved'"
            ],
        )

    def test_a_graph_whose_dependencies_disagree_with_its_images_is_refused(self) -> None:
        self.stage("SparkEngine.exe", build_pe(["msvcp140.dll", "SDL2.dll"]))
        graph = self.walk()
        graph["dependencies"] = [dep for dep in graph["dependencies"] if dep["name"] != "sdl2.dll"]
        with self.assertRaises(pe_imports.ClosureError) as raised:
            pe_imports.validate_graph(graph)
        self.assertIn("do not match the images' imports", str(raised.exception))

    def test_a_package_local_third_party_dll_is_declared_by_its_authority_identity(self) -> None:
        # The row also requires its operating-system DLLs, so the product imports them.
        os_required = [
            AUTHORITY.by_identity[key]["name"]
            for key in AUTHORITY.required_keys(NULLRHI_ID)
            if key[1] == "system"
        ]
        self.stage(
            "SparkEngine.exe",
            build_pe(["msvcp140.dll", "vcruntime140_1.dll", "SDL2.dll"] + os_required),
        )
        self.stage("SDL2.dll", build_pe(["vcruntime140.dll"]))
        graph = pe_imports.walk_package(self.package, SDL2_AUTHORITY, ["SparkEngine.exe"])
        closure = self.closure(
            ("msvcp140.dll", "vcredist"), ("vcruntime140.dll", "vcredist"), ("vcruntime140_1.dll", "vcredist")
        ) + [
            {"name": "SDL2", "version": SDL2_VERSION, "source": "bundled"}
        ] + [
            {"name": name, "version": "10.0.26100.1", "source": "system"} for name in os_required
        ]
        self.assertEqual(pe_imports.closure_errors(graph, closure, SDL2_AUTHORITY), [])
        self.assertEqual(bundle_verify.check_dependency_closure(NULLRHI_ID, closure, SDL2_AUTHORITY), [])

        by_file_name = (
            closure[:3]
            + [{"name": "sdl2.dll", "version": SDL2_VERSION, "source": "bundled"}]
            + closure[4:]
        )
        self.assertEqual(
            pe_imports.closure_errors(graph, by_file_name, SDL2_AUTHORITY),
            [
                "measured import 'sdl2.dll' (imported by SparkEngine.exe) (package-local image "
                "of 'SDL2') is not declared in the dependency closure",
                "declared dependency 'sdl2.dll' is an image file name; declare the authority "
                "identity 'SDL2' instead",
            ],
        )

    def test_an_app_local_redistributable_is_declared_under_its_runtime_source(self) -> None:
        self.stage("SparkEngine.exe", build_pe(["msvcp140.dll"]))
        self.stage("msvcp140.dll", build_pe())
        graph = self.walk()
        self.assertEqual(self.resolution(graph, "msvcp140.dll")["resolution"], "package")
        self.assertEqual(pe_imports.closure_errors(graph, self.closure(("msvcp140.dll", "vcredist")), AUTHORITY), [])
        self.assertIn(
            "declared from 'bundled' but the authority resolves it from 'vcredist'",
            pe_imports.closure_errors(graph, self.closure(("msvcp140.dll", "bundled")), AUTHORITY)[0],
        )

    def test_packaged_msvcp140_2_requires_its_own_vcredist_identity(self) -> None:
        self.stage("SparkEditor.exe", build_pe(["MSVCP140_2.dll"]))
        self.stage("SparkRuntime.dll", build_pe(["msvcp140_2.dll"]))
        self.stage("msvcp140_2.dll", build_pe(["msvcp140.dll"]))
        self.stage("msvcp140.dll", build_pe())
        graph = self.walk(["SparkEditor.exe", "SparkRuntime.dll"])
        runtime = self.resolution(graph, "msvcp140_2.dll")
        self.assertEqual(runtime["resolution"], "package")
        self.assertEqual(runtime["importedBy"], ["SparkEditor.exe", "SparkRuntime.dll"])

        base = self.closure(("msvcp140.dll", "vcredist"))
        closure = base + self.closure(("msvcp140_2.dll", "vcredist"))
        self.assertEqual(pe_imports.closure_errors(graph, closure, AUTHORITY), [])

        missing = (
            "measured import 'msvcp140_2.dll' (imported by SparkEditor.exe, SparkRuntime.dll) "
            "is not declared in the dependency closure"
        )
        self.assertEqual(pe_imports.closure_errors(graph, base, AUTHORITY), [missing])
        wrong_name = base + self.closure(("msvcp140_1.dll", "vcredist"))
        self.assertEqual(
            pe_imports.closure_errors(graph, wrong_name, AUTHORITY),
            [missing, "declared dependency 'msvcp140_1.dll' is not imported by any image in the package"],
        )
        wrong_source = base + self.closure(("msvcp140_2.dll", "bundled"))
        self.assertEqual(
            pe_imports.closure_errors(graph, wrong_source, AUTHORITY),
            ["'msvcp140_2.dll' is declared from 'bundled' but the authority resolves it from 'vcredist'"],
        )

    def test_an_app_local_system_library_is_rejected(self) -> None:
        self.stage("SparkEngine.exe", build_pe(["msvcp140.dll", "d3d11.dll"]))
        self.stage("d3d11.dll", build_pe())
        errors = pe_imports.closure_errors(
            self.walk(), self.closure(("msvcp140.dll", "vcredist"), ("d3d11.dll", "system")), AUTHORITY
        )
        self.assertIn(
            "package-local 'd3d11.dll' is a 'system' platformRuntime library that must come from the OS; "
            "the package must not ship it",
            errors,
        )

    def test_a_shipped_known_dll_does_not_excuse_the_os_import(self) -> None:
        self.stage("SparkEngine.exe", build_pe(["msvcp140.dll", "KERNEL32.dll"]))
        self.stage("kernel32.dll", build_pe())
        graph = self.walk(["SparkEngine.exe", "kernel32.dll"])
        # The shipped copy never loads: the import still resolves to the OS library.
        self.assertEqual(
            self.resolution(graph, "kernel32.dll"),
            {
                "name": "kernel32.dll",
                "importedBy": ["SparkEngine.exe"],
                "resolution": "platform",
                "source": "system",
            },
        )
        errors = pe_imports.closure_errors(graph, self.closure(("msvcp140.dll", "vcredist")), AUTHORITY)
        self.assertEqual(
            errors,
            [
                "first-party image 'kernel32.dll' is a KnownDLL the loader always maps from the "
                "system directory, not a product image",
            ],
        )
        # Nor does the shipped file stand in for declaring the OS library.
        self.assertEqual(
            pe_imports.closure_errors(
                self.walk(), self.closure(("msvcp140.dll", "vcredist")), AUTHORITY
            ),
            [
                "measured import 'kernel32.dll' (imported by SparkEngine.exe) is not declared "
                "in the dependency closure",
            ],
        )

    def test_a_runtime_or_third_party_name_is_not_a_first_party_image(self) -> None:
        self.stage("SparkEngine.exe", build_pe(["msvcp140.dll"]))
        self.stage("msvcp140.dll", build_pe())
        self.stage("sdl2.dll", build_pe())
        graph = pe_imports.walk_package(
            self.package, SDL2_AUTHORITY, ["SparkEngine.exe", "msvcp140.dll", "sdl2.dll"]
        )
        errors = pe_imports.closure_errors(graph, [], SDL2_AUTHORITY)
        self.assertIn(
            "first-party image 'msvcp140.dll' is the 'vcredist' platformRuntime library of that name, "
            "not a product image",
            errors,
        )
        self.assertIn(
            "first-party image 'sdl2.dll' is the image of third-party dependency 'SDL2', not a product image",
            errors,
        )

    def test_a_graph_forged_to_ship_a_known_dll_is_refused(self) -> None:
        self.stage("SparkEngine.exe", build_pe(["msvcp140.dll", "kernel32.dll"]))
        graph = self.walk()
        forged_image = dict(graph["images"][0], path="kernel32.dll", sha256="0" * 64, imports=[])
        graph["images"].append(forged_image)
        graph["firstPartyImages"].append("kernel32.dll")
        dep = self.resolution(graph, "kernel32.dll")
        dep["resolution"] = "package"
        dep["packagePath"] = "kernel32.dll"
        del dep["source"]
        pe_imports.validate_graph(graph)
        self.assertEqual(
            pe_imports.graph_authority_errors(graph, AUTHORITY),
            [
                "import graph resolves 'kernel32.dll' to the package, but the loader never takes "
                "that name from the application directory"
            ],
        )
        self.assertIn(
            "first-party image 'kernel32.dll' is a KnownDLL the loader always maps from the "
            "system directory, not a product image",
            pe_imports.closure_errors(graph, self.closure(("msvcp140.dll", "vcredist")), AUTHORITY),
        )

    def test_a_package_resolution_to_another_image_is_refused(self) -> None:
        self.stage("SparkEngine.exe", build_pe(["msvcp140.dll", "SDL2.dll"]))
        self.stage("SDL2.dll", build_pe())
        self.stage("plugins/sdl2.dll", build_pe())
        for path in ("SparkEngine.exe", "plugins/sdl2.dll"):
            graph = self.walk()
            self.resolution(graph, "sdl2.dll")["packagePath"] = path
            with self.assertRaises(pe_imports.ClosureError) as raised:
                pe_imports.validate_graph(graph)
            self.assertIn("does not resolve to the package-root image of its name", str(raised.exception))

    def test_a_declaration_carrying_measured_fields_is_refused(self) -> None:
        with self.assertRaises(pe_imports.ClosureError) as raised:
            pe_imports.parse_declaration(
                {"dependencyClosure": [{"name": "msvcp140.dll", "version": "14.0.0.0",
                                        "source": "vcredist", "sha256": "0" * 64}]}
            )
        self.assertIn("measured, not declared", str(raised.exception))


class TestPeImportsCli(PackageTestCase):
    SCRIPT = CERT_DIR / "pe_imports.py"

    def run_cli(self, plan: dict[str, Any]) -> subprocess.CompletedProcess[bytes]:
        plan_path = self.tmp / "plan.json"
        plan_path.write_text(json.dumps(plan), encoding="utf-8")
        return subprocess.run(
            [sys.executable, str(self.SCRIPT), "--package-root", str(self.package), "--plan", str(plan_path)],
            capture_output=True,
            check=False,
            timeout=60,
        )

    def test_a_consistent_package_exits_zero_with_the_canonical_graph(self) -> None:
        self.stage("SparkEngine.exe", build_pe(["msvcp140.dll"]))
        result = self.run_cli({"firstPartyImages": ["SparkEngine.exe"],
                               "dependencyClosure": self.closure(("msvcp140.dll", "vcredist"))})
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, pe_imports.encode_graph(self.walk()))

    def test_an_undeclared_import_exits_one_but_still_prints_the_graph(self) -> None:
        self.stage("SparkEngine.exe", build_pe(["msvcp140.dll", "SDL2.dll"]))
        self.stage("SDL2.dll", build_pe())
        result = self.run_cli({"dependencyClosure": self.closure(("msvcp140.dll", "vcredist"))})
        self.assertEqual(result.returncode, 1)
        self.assertIn(b"package-local 'sdl2.dll' (imported by SparkEngine.exe) is neither", result.stderr)
        pe_imports.validate_graph(pe_imports.load_json_bytes(result.stdout, "stdout"))

    def test_a_malformed_image_exits_two_with_nothing_on_stdout(self) -> None:
        self.stage("SparkEngine.exe", build_pe(["msvcp140.dll"])[:0x160])
        result = self.run_cli({"dependencyClosure": self.closure(("msvcp140.dll", "vcredist"))})
        self.assertEqual(result.returncode, 2)
        self.assertEqual(result.stdout, b"")
        self.assertIn(b"section table is truncated", result.stderr)


class TestMeasuredClosureBinding(BundleTestCase):
    """The validator re-checks the record's closure against its import graph."""

    def _graph_artifact(self, record: dict[str, Any]) -> dict[str, Any]:
        return next(
            artifact
            for artifact in record["probes"]["dependency_closure"]["artifacts"]
            if artifact["path"].endswith(pe_imports.GRAPH_SUFFIX)
        )

    def test_a_closure_without_an_import_graph_cannot_certify(self) -> None:
        """The old collector copied the plan's closure; that record must now fail."""

        def mutate(record: dict[str, Any]) -> None:
            artifacts = record["probes"]["dependency_closure"]["artifacts"]
            graph = self._graph_artifact(record)
            artifacts.remove(graph)
            (self.bundle.artifact_root / record["rowId"] / graph["path"]).unlink()
            self.bundle.reseal(record)

        self.rejectRecord(mutate, "must carry exactly one PE import graph")

    def test_a_closure_that_omits_a_measured_import_is_rejected(self) -> None:
        def mutate(record: dict[str, Any]) -> None:
            dropped = next(d for d in record["dependencyClosure"] if d["name"] == "dxgi.dll")
            record["dependencyClosure"].remove(dropped)
            (self.bundle.artifact_root / record["rowId"] / dropped["path"]).unlink()
            self.bundle.reseal(record)

        self.rejectRecord(
            mutate,
            "dependency closure: measured import 'dxgi.dll' (imported by SparkEngine.exe) "
            "is not declared in the dependency closure",
        )

    def test_a_graph_rewritten_to_launder_an_import_is_rejected(self) -> None:
        def mutate(record: dict[str, Any]) -> None:
            graph_artifact = self._graph_artifact(record)
            path = self.bundle.artifact_root / record["rowId"] / graph_artifact["path"]
            graph = json.loads(path.read_bytes())
            dep = next(d for d in graph["dependencies"] if d["name"] == "dxgi.dll")
            dep["resolution"] = "api-set"
            del dep["source"]
            payload = pe_imports.encode_graph(graph)
            path.write_bytes(payload)
            graph_artifact["sha256"] = hashlib.sha256(payload).hexdigest()
            graph_artifact["sizeBytes"] = len(payload)
            self.bundle.reseal(record)

        self.rejectRecord(
            mutate,
            "import graph classifies 'dxgi.dll' as 'api-set', but the dependency "
            "authority makes it 'platform'",
        )

    def test_a_malformed_graph_is_rejected(self) -> None:
        def mutate(record: dict[str, Any]) -> None:
            graph_artifact = self._graph_artifact(record)
            path = self.bundle.artifact_root / record["rowId"] / graph_artifact["path"]
            payload = b'{"schemaVersion": 1, "schemaVersion": 1}'
            path.write_bytes(payload)
            graph_artifact["sha256"] = hashlib.sha256(payload).hexdigest()
            graph_artifact["sizeBytes"] = len(payload)
            self.bundle.reseal(record)

        self.rejectRecord(mutate, "PE import graph is malformed")


class TestPackageLocalThirdPartyCertifies(BundleTestCase):
    """A package shipping a reviewed vendored DLL certifies end to end."""

    def setUp(self) -> None:
        super().setUp()
        self.bundle = Bundle(self.tmp, SDL2_AUTHORITY)

    def _ship_sdl2(self, record: dict[str, Any], declared_name: str) -> None:
        row_id = record["rowId"]
        package = self.tmp / "packages" / f"{row_id}-sdl2"
        package.mkdir(parents=True)
        probe = record["probes"]["dependency_closure"]
        old = next(a for a in probe["artifacts"] if a["path"].endswith(pe_imports.GRAPH_SUFFIX))
        old_graph = json.loads((self.bundle.artifact_root / row_id / old["path"]).read_bytes())
        for image in old_graph["images"]:
            # Rebuild each image from its measured imports; the exe gains SDL2.dll.
            imports = image["imports"] + (["SDL2.dll"] if image["path"] == "SparkEngine.exe" else [])
            (package / image["path"]).write_bytes(build_pe(imports, image["delayImports"]))
        (package / "SDL2.dll").write_bytes(build_pe(["vcruntime140.dll"]))
        graph = pe_imports.walk_package(package, SDL2_AUTHORITY, old_graph["firstPartyImages"])
        payload = pe_imports.encode_graph(graph)
        digest = hashlib.sha256(payload).hexdigest()
        probe["artifacts"].remove(old)
        (self.bundle.artifact_root / row_id / old["path"]).unlink()
        probe["artifacts"].append(
            self.bundle._write_artifact(row_id, f"dependency_closure/{digest}{pe_imports.GRAPH_SUFFIX}", payload)
        )
        artifact = self.bundle._write_artifact(row_id, "deps/SDL2", b"binary image of SDL2\n")
        record["dependencyClosure"].append(
            {"name": declared_name, "version": SDL2_VERSION, "source": "bundled", **artifact}
        )
        self.bundle.reseal(record)

    def test_a_package_with_a_reviewed_sdl2_dll_certifies(self) -> None:
        self._ship_sdl2(self.bundle.primary, "SDL2")
        self.assertCertified(self.bundle.validate(authority=SDL2_AUTHORITY))

    def test_declaring_the_dll_file_name_instead_of_the_identity_is_rejected(self) -> None:
        self._ship_sdl2(self.bundle.primary, "sdl2.dll")
        self.assertRejected(
            self.bundle.validate(authority=SDL2_AUTHORITY),
            "declare the authority identity 'SDL2' instead",
        )


class TestCollectorMeasuresTheClosure(PackageTestCase):
    """collect_evidence records what the walk measured, never the plan's list."""

    @staticmethod
    def _row_closure() -> list[dict[str, str]]:
        # A passing row probe must satisfy the same authority as its bundle.
        # The old two-CRT fixture omitted libraries required by this row.
        plan = collector.load_plan(REPO_ROOT / "docs/certification/plans" / f"{NULLRHI_ID}.json")
        return pe_imports.parse_declaration(plan).closure

    def _plan(self, **extra: Any) -> Path:
        plan = {
            "schemaVersion": 1,
            "rowId": NULLRHI_ID,
            "probes": {"launch": {"command": [sys.executable, "-c", "pass"]}},
            "firstPartyImages": ["SparkEngine.exe"],
            "dependencyClosure": self._row_closure(),
        }
        plan.update(extra)
        path = self.tmp / "plan.json"
        path.write_text(json.dumps(plan), encoding="utf-8")
        return path

    def _measure(self, plan: Path) -> tuple[dict[str, Any], list[dict[str, Any]] | None, Path]:
        artifact_dir = self.tmp / "artifacts" / NULLRHI_ID
        artifact_dir.mkdir(parents=True)
        probe, closure = collector.measure_dependency_closure(
            plan,
            self.package,
            pe_imports.parse_declaration(collector.load_plan(plan)),
            repo_root=REPO_ROOT,
            artifact_dir=artifact_dir,
        )
        return probe, closure, artifact_dir

    def test_a_consistent_package_yields_a_measured_passing_probe(self) -> None:
        names = [entry["name"] for entry in self._row_closure()]
        self.stage("SparkEngine.exe", build_pe(names))
        probe, closure, artifact_dir = self._measure(self._plan())

        self.assertEqual((probe["status"], probe["exitCode"]), ("pass", 0))
        graph_paths = [a["path"] for a in probe["artifacts"] if a["path"].endswith(pe_imports.GRAPH_SUFFIX)]
        self.assertEqual(len(graph_paths), 1)
        graph_bytes = (artifact_dir / graph_paths[0]).read_bytes()
        self.assertEqual(graph_bytes, pe_imports.encode_graph(self.walk()))
        self.assertEqual(
            graph_paths[0], f"dependency_closure/{hashlib.sha256(graph_bytes).hexdigest()}.imports.json"
        )

        self.assertEqual([entry["name"] for entry in closure], names)
        finding = json.loads((artifact_dir / closure[0]["path"]).read_bytes())
        self.assertEqual(
            finding["imports"],
            [{"name": "msvcp140.dll", "resolution": "platform", "importedBy": ["SparkEngine.exe"]}],
        )
        self.assertEqual(finding["importGraphSha256"], hashlib.sha256(graph_bytes).hexdigest())

        record = {"probes": {"dependency_closure": probe}, "dependencyClosure": closure}
        errors, digest = bundle_verify.verify_bundle(
            record, artifact_root=self.tmp / "artifacts", row_id=NULLRHI_ID
        )
        self.assertEqual(errors, [])
        self.assertIsNotNone(digest)
        self.assertEqual(
            bundle_verify.check_measured_closure(
                record, artifact_root=self.tmp / "artifacts", row_id=NULLRHI_ID, authority=AUTHORITY
            ),
            [],
        )

    def test_an_undeclared_import_makes_the_probe_fail(self) -> None:
        names = [entry["name"] for entry in self._row_closure()]
        self.stage("SparkEngine.exe", build_pe(names + ["SDL2.dll"]))
        self.stage("SDL2.dll", build_pe())
        probe, closure, _artifact_dir = self._measure(self._plan())
        self.assertEqual((probe["status"], probe["exitCode"]), ("fail", 1))
        self.assertIn("package-local 'sdl2.dll' (imported by SparkEngine.exe) is neither", probe["detail"])
        self.assertIsNotNone(closure)

    def test_an_incomplete_row_declaration_makes_the_probe_fail(self) -> None:
        self.stage("SparkEngine.exe", build_pe(["msvcp140.dll", "vcruntime140.dll"]))
        plan = self._plan(dependencyClosure=self.closure(
            ("msvcp140.dll", "vcredist"), ("vcruntime140.dll", "vcredist")
        ))
        probe, closure, _artifact_dir = self._measure(plan)
        self.assertEqual((probe["status"], probe["exitCode"]), ("fail", 1))
        self.assertIn("dependencyClosure is missing 'vcruntime140_1.dll'", probe["detail"])
        self.assertIsNotNone(closure)

    def test_an_unmeasurable_package_records_no_closure(self) -> None:
        self.stage("SparkEngine.exe", build_pe(["msvcp140.dll"])[:0x80])
        probe, closure, _artifact_dir = self._measure(self._plan())
        self.assertEqual((probe["status"], probe["exitCode"]), ("fail", 2))
        self.assertIsNone(closure)

    def _args(self, plan: Path, package_root: Path | None) -> argparse.Namespace:
        return argparse.Namespace(
            repo_root=REPO_ROOT, plan=plan, row_id=None, package_root=package_root
        )

    def test_a_declared_closure_without_a_package_is_refused(self) -> None:
        with self.assertRaises(collector.CollectionError) as raised:
            collector.collect(self._args(self._plan(), None))
        self.assertIn("can only be recorded from a measured package", str(raised.exception))

    def test_a_package_root_alongside_a_closure_probe_is_refused(self) -> None:
        plan = self._plan(probes={"dependency_closure": {"command": [sys.executable, "-c", "pass"]}})
        with self.assertRaises(collector.CollectionError) as raised:
            collector.collect(self._args(plan, self.package))
        self.assertIn("must not also declare a dependency_closure probe", str(raised.exception))

    def test_a_package_root_without_a_declared_closure_is_refused(self) -> None:
        plan = self._plan(dependencyClosure=[])
        with self.assertRaises(collector.CollectionError) as raised:
            collector.collect(self._args(plan, self.package))
        self.assertIn("needs the plan to declare the dependencyClosure", str(raised.exception))

    def test_a_plan_declaring_measured_fields_is_refused(self) -> None:
        closure = self.closure(("msvcp140.dll", "vcredist"))
        closure[0]["path"] = "deps/msvcp140.dll"
        with self.assertRaises(collector.CollectionError) as raised:
            collector.load_plan(self._plan(dependencyClosure=closure))
        self.assertIn("measured, not declared", str(raised.exception))


class TestDependencyAuthority(unittest.TestCase):
    def test_committed_authority_matches_the_manifest(self) -> None:
        authority = vc.load_authority(REPO_ROOT)
        self.assertGreater(len(authority.by_identity), 10)

    def test_authority_records_the_manifest_digest(self) -> None:
        document = json.loads(
            (REPO_ROOT / da.AUTHORITY_RELPATH).read_text(encoding="utf-8")
        )
        measured = da.manifest_digest((REPO_ROOT / da.LOCK_RELPATH).read_bytes())
        self.assertEqual(document["sourceSha256"], measured)

    def test_authority_carries_every_manifest_entry(self) -> None:
        text = (REPO_ROOT / da.LOCK_RELPATH).read_text(encoding="utf-8")
        entries, _ = da.parse_lock(text)
        document = json.loads(
            (REPO_ROOT / da.AUTHORITY_RELPATH).read_text(encoding="utf-8")
        )
        self.assertEqual(
            {entry["name"] for entry in entries},
            {entry["name"] for entry in document["thirdParty"]},
        )

    def test_submodule_pins_are_resolved_to_exact_revisions(self) -> None:
        document = json.loads(
            (REPO_ROOT / da.AUTHORITY_RELPATH).read_text(encoding="utf-8")
        )
        for entry in document["thirdParty"]:
            self.assertNotIn("${", entry["version"], entry["name"])

    def test_manifest_blob_claims_match_the_files_head_tracks(self) -> None:
        # A "(<file> blob <sha>)" version is an identity claim; the stb_image
        # stub was rewritten while the manifest still named the old blob.
        text = (REPO_ROOT / da.LOCK_RELPATH).read_text(encoding="utf-8")
        entries, _ = da.parse_lock(text)
        verified = da.verify_blob_claims(entries, da.head_blob_lookup(REPO_ROOT))
        self.assertGreaterEqual(verified, 3)
        stb = next(entry for entry in entries if entry["name"] == "stb_image")
        self.assertIn("repo-authored", stb["version"])

    def test_a_stale_blob_claim_is_refused(self) -> None:
        entry = da._split_entry(
            "stb_image|u|snapshot (stb_image.h blob " + "a" * 40 + ")|MIT|"
            "ThirdParty/Utils/stb|f|m|fb|WARN|notice"
        )
        seen: list[str] = []

        def lookup(relative: str) -> str:
            seen.append(relative)
            return "b" * 40

        with self.assertRaises(da.AuthorityError) as raised:
            da.verify_blob_claims([entry], lookup)
        self.assertIn("HEAD holds blob " + "b" * 40, str(raised.exception))
        self.assertEqual(seen, ["ThirdParty/Utils/stb/stb_image.h"])

    def test_a_blob_claim_for_an_untracked_file_is_refused(self) -> None:
        entry = da._split_entry(
            "x|u|snapshot (gone.h blob " + "a" * 40 + ")|MIT|ThirdParty/X|f|m|fb|WARN|n"
        )
        with self.assertRaises(da.AuthorityError) as raised:
            da.verify_blob_claims([entry], lambda _relative: None)
        self.assertIn("HEAD tracks no such file", str(raised.exception))

    def test_a_blob_claim_naming_a_path_is_refused(self) -> None:
        entry = da._split_entry(
            "x|u|snapshot (../a.h blob " + "a" * 40 + ")|MIT|ThirdParty/X|f|m|fb|WARN|n"
        )
        with self.assertRaises(da.AuthorityError):
            da.verify_blob_claims([entry], lambda _relative: "a" * 40)

    def test_a_manifest_entry_with_too_few_fields_is_refused(self) -> None:
        with self.assertRaises(da.AuthorityError):
            da._split_entry("name|url|version")

    def test_a_manifest_entry_with_a_blank_field_is_refused(self) -> None:
        with self.assertRaises(da.AuthorityError):
            da._split_entry("name|url||MIT|path|files|macro|fallback|ERROR|notice")

    def test_an_unknown_severity_is_refused(self) -> None:
        with self.assertRaises(da.AuthorityError):
            da._split_entry("n|u|v|MIT|p|f|m|fb|MAYBE|notice")

    def test_unresolved_variable_is_refused(self) -> None:
        with self.assertRaises(da.AuthorityError):
            da.substitute("${_missing}", {})

    def test_authority_with_both_version_forms_is_refused(self) -> None:
        with self.assertRaises(da.AuthorityError):
            da._validate_entry(
                {
                    "name": "x.dll",
                    "source": "system",
                    "version": "1.0",
                    "versionPattern": "^1.0$",
                },
                "entry",
                exact_version=False,
            )

    def test_authority_with_an_unanchored_pattern_is_refused(self) -> None:
        with self.assertRaises(da.AuthorityError):
            da._validate_entry(
                {"name": "x.dll", "source": "system", "versionPattern": "1.0"},
                "entry",
                exact_version=False,
            )

    def test_authority_with_an_unknown_source_is_refused(self) -> None:
        with self.assertRaises(da.AuthorityError):
            da._validate_entry(
                {"name": "x.dll", "source": "internet", "version": "1"},
                "entry",
                exact_version=True,
            )

    def test_duplicate_identity_in_the_authority_is_refused(self) -> None:
        with self.assertRaises(da.AuthorityError):
            da.Authority(
                {
                    "thirdParty": [
                        {"name": "Dup", "source": "bundled", "version": "1", "requiredForRows": []}
                    ],
                    "platformRuntime": [
                        {"name": "dup", "source": "bundled", "version": "1", "requiredForRows": []}
                    ],
                }
            )

    def test_image_names_map_a_package_dll_to_its_identity(self) -> None:
        self.assertEqual(SDL2_AUTHORITY.package_images, {"sdl2.dll": ("SDL2", "bundled")})
        self.assertEqual(AUTHORITY.package_images, {})

    def test_malformed_image_names_are_refused(self) -> None:
        for images, needle in (
            (["SDL2.dll"], "not a lower-case .dll file name"),
            (["bin/sdl2.dll"], "not a lower-case .dll file name"),
            (["sdl2.exe"], "not a lower-case .dll file name"),
            (["api-ms-win-core-file-l1-1-0.dll"], "API set"),
            ([], "non-empty list"),
            (["b.dll", "a.dll"], "sorted and unique"),
        ):
            with self.assertRaises(da.AuthorityError) as raised:
                authority_with_images({"SDL2": images})
            self.assertIn(needle, str(raised.exception))

    def test_an_image_name_mapped_twice_is_refused(self) -> None:
        with self.assertRaises(da.AuthorityError) as raised:
            authority_with_images({"SDL2": ["shared.dll"], "zstd": ["shared.dll"]})
        self.assertIn("maps image 'shared.dll' to more than one dependency", str(raised.exception))
        with self.assertRaises(da.AuthorityError):
            authority_with_images({"SDL2": ["msvcp140.dll"]})

    def test_image_names_on_a_platform_runtime_entry_are_refused(self) -> None:
        document = copy.deepcopy(AUTHORITY.document)
        document["platformRuntime"][0]["imageNames"] = ["msvcp140.dll"]
        with self.assertRaises(da.AuthorityError) as raised:
            da.validate_authority_document(document)
        self.assertIn("imageNames belongs to thirdParty entries only", str(raised.exception))

    def test_drift_from_the_manifest_is_detected(self) -> None:
        document = json.loads(
            (REPO_ROOT / da.AUTHORITY_RELPATH).read_text(encoding="utf-8")
        )
        document["sourceSha256"] = "0" * 64
        tmp = Path(tempfile.mkdtemp(prefix="plt200-auth-"))
        self.addCleanup(shutil.rmtree, tmp, ignore_errors=True)
        fake_root = tmp / "repo"
        (fake_root / "docs" / "certification").mkdir(parents=True)
        (fake_root / "ThirdParty").mkdir(parents=True)
        shutil.copy(REPO_ROOT / da.LOCK_RELPATH, fake_root / da.LOCK_RELPATH)
        (fake_root / da.AUTHORITY_RELPATH).write_text(
            json.dumps(document), encoding="utf-8"
        )
        with self.assertRaises(vc.CertificationError) as ctx:
            vc.load_authority(fake_root)
        self.assertIn("regenerate", str(ctx.exception))


# ═══════════════════════════════════════════════════════════════════════════
# Evidence discovery.
# ═══════════════════════════════════════════════════════════════════════════


class TestEvidenceDiscovery(BundleTestCase):
    def test_missing_evidence_directory_is_refused(self) -> None:
        with self.assertRaises(vc.CertificationError) as ctx:
            vc.discover_evidence_files(self.tmp / "absent")
        self.assertIn("unusable", str(ctx.exception))

    def test_a_file_where_the_directory_should_be_is_refused(self) -> None:
        impostor = self.tmp / "impostor"
        impostor.write_text("{}", encoding="utf-8")
        with self.assertRaises(vc.CertificationError):
            vc.discover_evidence_files(impostor)

    def test_gitkeep_is_allowed(self) -> None:
        self.bundle.write()
        (self.bundle.evidence_dir / ".gitkeep").write_text("", encoding="utf-8")
        self.assertEqual(len(vc.discover_evidence_files(self.bundle.evidence_dir)), 2)

    def test_an_unexpected_entry_is_refused(self) -> None:
        self.bundle.write()
        (self.bundle.evidence_dir / "notes.txt").write_text("hi", encoding="utf-8")
        with self.assertRaises(vc.CertificationError) as ctx:
            vc.discover_evidence_files(self.bundle.evidence_dir)
        self.assertIn("unexpected entry", str(ctx.exception))

    def test_a_subdirectory_is_refused(self) -> None:
        self.bundle.write()
        (self.bundle.evidence_dir / "nested").mkdir()
        with self.assertRaises(vc.CertificationError) as ctx:
            vc.discover_evidence_files(self.bundle.evidence_dir)
        self.assertIn("not a plain file", str(ctx.exception))

    def test_an_empty_directory_cannot_certify(self) -> None:
        empty = self.tmp / "empty"
        empty.mkdir()
        self.bundle.write()
        result = vc.load_and_validate(
            self.bundle.root / "matrix.json",
            empty,
            now=NOW,
            artifact_root=self.bundle.artifact_root,
            authority=AUTHORITY,
            trusted=trusted(),
        )
        self.assertRejected(result, "No evidence record found")

    @unittest.skipIf(os.name != "nt", "case-insensitive collision needs a case-folding FS")
    def test_case_colliding_record_names_are_refused(self) -> None:
        self.bundle.write()
        # On a case-folding filesystem these are one file, which is exactly the
        # ambiguity the check exists to refuse on the case-sensitive ones.
        self.assertEqual(len(vc.discover_evidence_files(self.bundle.evidence_dir)), 2)


# ═══════════════════════════════════════════════════════════════════════════
# Strict JSON and bounded documents.
# ═══════════════════════════════════════════════════════════════════════════


class TestStrictJson(unittest.TestCase):
    def test_duplicate_keys_are_rejected(self) -> None:
        with self.assertRaises(vc.CertificationError) as ctx:
            vc.parse_strict_json('{"a": 1, "a": 2}')
        self.assertIn("uplicate", str(ctx.exception))

    def test_nan_is_rejected(self) -> None:
        with self.assertRaises(vc.CertificationError):
            vc.parse_strict_json('{"a": NaN}')

    def test_infinity_is_rejected(self) -> None:
        with self.assertRaises(vc.CertificationError):
            vc.parse_strict_json('{"a": Infinity}')

    def test_negative_infinity_is_rejected(self) -> None:
        with self.assertRaises(vc.CertificationError):
            vc.parse_strict_json('{"a": -Infinity}')

    def test_malformed_json_is_rejected(self) -> None:
        with self.assertRaises(vc.CertificationError):
            vc.parse_strict_json("{not json}")

    def test_deeply_nested_json_is_rejected(self) -> None:
        payload = "[" * 60 + "]" * 60
        with self.assertRaises(vc.CertificationError):
            vc.parse_strict_json(payload)

    def test_valid_json_is_accepted(self) -> None:
        self.assertEqual(vc.parse_strict_json('{"a": 1}'), {"a": 1})


class TestBoundedDocuments(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = Path(tempfile.mkdtemp(prefix="plt200-docs-"))
        self.addCleanup(shutil.rmtree, self.tmp, ignore_errors=True)

    def test_oversized_document_is_refused_on_size(self) -> None:
        big = self.tmp / "big.json"
        big.write_bytes(b'{"a": "' + b"x" * (vc.MAX_DOCUMENT_BYTES + 16) + b'"}')
        with self.assertRaises(vc.CertificationError) as ctx:
            vc.load_strict_json(big)
        self.assertIn("max", str(ctx.exception))

    def test_missing_document_is_refused(self) -> None:
        with self.assertRaises(vc.CertificationError):
            vc.load_strict_json(self.tmp / "absent.json")

    def test_non_utf8_document_is_refused(self) -> None:
        bad = self.tmp / "bad.json"
        bad.write_bytes(b"\xff\xfe{}")
        with self.assertRaises(vc.CertificationError):
            vc.load_strict_json(bad)

    def test_byte_order_mark_is_refused(self) -> None:
        bom = self.tmp / "bom.json"
        bom.write_bytes("\ufeff{}".encode("utf-8"))
        with self.assertRaises(vc.CertificationError) as ctx:
            vc.load_strict_json(bom)
        self.assertIn("byte-order mark", str(ctx.exception))


# ═══════════════════════════════════════════════════════════════════════════
# The schema engine itself.
# ═══════════════════════════════════════════════════════════════════════════


class TestSchemaContract(unittest.TestCase):
    def test_both_schemas_compile(self) -> None:
        for schema in (vc._EV_SCHEMA, vc._MX_SCHEMA):
            CompiledSchema(schema)

    def test_schemas_are_valid_draft_2020_12(self) -> None:
        try:
            import jsonschema
        except ImportError:
            self.skipTest("jsonschema is not installed")
        for schema in (vc._EV_SCHEMA, vc._MX_SCHEMA):
            jsonschema.Draft202012Validator.check_schema(schema)

    def test_unknown_keyword_is_refused_rather_than_ignored(self) -> None:
        with self.assertRaises(SchemaError) as ctx:
            CompiledSchema({"type": "object", "unevaluatedProperties": False})
        self.assertIn("unsupported schema keyword", str(ctx.exception))

    def test_open_objects_are_refused(self) -> None:
        with self.assertRaises(SchemaError):
            CompiledSchema({"type": "object", "additionalProperties": True})

    def test_dangling_ref_is_refused(self) -> None:
        with self.assertRaises(SchemaError):
            CompiledSchema({"$ref": "#/$defs/Nope", "$defs": {}})

    def test_remote_ref_is_refused(self) -> None:
        with self.assertRaises(SchemaError):
            CompiledSchema({"$ref": "https://example.invalid/s.json"})

    def test_unsupported_format_is_refused(self) -> None:
        with self.assertRaises(SchemaError):
            CompiledSchema({"type": "string", "format": "email"})

    def test_probe_categories_come_from_the_schema(self) -> None:
        self.assertIn("dependency_closure", vc.ALL_PROBE_CATEGORIES)
        self.assertEqual(len(vc.ALL_PROBE_CATEGORIES), 13)


class TestSchemaEngine(unittest.TestCase):
    @staticmethod
    def _errors(schema: dict[str, Any], value: Any) -> list[str]:
        return CompiledSchema(schema).validate(value)

    def test_true_is_not_an_integer(self) -> None:
        self.assertTrue(self._errors({"type": "integer"}, True))

    def test_false_is_not_an_integer(self) -> None:
        self.assertTrue(self._errors({"type": "integer"}, False))

    def test_true_is_not_a_number(self) -> None:
        self.assertTrue(self._errors({"type": "number"}, True))

    def test_integer_is_accepted(self) -> None:
        self.assertEqual(self._errors({"type": "integer"}, 5), [])

    def test_whole_float_is_an_integer(self) -> None:
        self.assertEqual(self._errors({"type": "integer"}, 5.0), [])

    def test_fractional_float_is_not_an_integer(self) -> None:
        self.assertTrue(self._errors({"type": "integer"}, 5.5))

    def test_const_one_does_not_match_true(self) -> None:
        self.assertTrue(self._errors({"const": 1}, True))

    def test_enum_zero_does_not_match_false(self) -> None:
        self.assertTrue(self._errors({"enum": [0]}, False))

    def test_object_where_scalar_expected_is_an_error_not_a_crash(self) -> None:
        self.assertTrue(self._errors({"enum": ["pass", "fail"]}, {}))

    def test_pattern_anchors_reject_a_trailing_newline(self) -> None:
        schema = {"type": "string", "pattern": "^[0-9a-f]{40}$"}
        self.assertEqual(self._errors(schema, "a" * 40), [])
        self.assertTrue(self._errors(schema, "a" * 40 + "\n"))

    def test_date_time_format_is_asserted(self) -> None:
        schema = {"type": "string", "format": "date-time"}
        self.assertEqual(self._errors(schema, "2026-08-28T12:00:00+00:00"), [])
        self.assertTrue(self._errors(schema, "not-a-date"))

    def test_naive_date_time_is_rejected(self) -> None:
        schema = {"type": "string", "format": "date-time"}
        self.assertTrue(self._errors(schema, "2026-08-28T12:00:00"))

    def test_unique_items_is_enforced(self) -> None:
        self.assertTrue(self._errors({"type": "array", "uniqueItems": True}, ["a", "a"]))

    def test_additional_properties_are_rejected(self) -> None:
        schema = {
            "type": "object",
            "additionalProperties": False,
            "properties": {"a": {"type": "string"}},
        }
        self.assertTrue(self._errors(schema, {"a": "x", "b": "y"}))

    def test_required_property_is_enforced(self) -> None:
        self.assertTrue(
            self._errors({"type": "object", "required": ["a"], "properties": {}}, {})
        )


class TestSchemaEnforcedOnRecords(BundleTestCase):
    def test_boolean_duration_is_rejected(self) -> None:
        self.rejectRecord(
            lambda r: r["probes"]["launch"].__setitem__("durationMs", True),
            "durationMs: expected type integer",
        )

    def test_boolean_ram_is_rejected(self) -> None:
        self.rejectRecord(
            lambda r: r["host"]["ram"].__setitem__("totalMb", True),
            "totalMb: expected type integer",
        )

    def test_boolean_size_bytes_is_rejected(self) -> None:
        self.rejectRecord(
            lambda r: r["probes"]["launch"]["artifacts"][0].__setitem__("sizeBytes", True),
            "sizeBytes: expected type integer",
        )

    def test_boolean_exit_code_is_rejected(self) -> None:
        self.rejectRecord(
            lambda r: r["probes"]["launch"].__setitem__("exitCode", True),
            "exitCode: expected type integer",
        )

    def test_object_valued_status_is_rejected(self) -> None:
        self.rejectRecord(
            lambda r: r["probes"]["launch"].__setitem__("status", {}), "probes.launch.status"
        )

    def test_list_valued_arch_is_rejected(self) -> None:
        self.rejectRecord(lambda r: r["host"].__setitem__("arch", []), "host.arch")

    def test_oversized_detail_is_rejected(self) -> None:
        self.rejectRecord(
            lambda r: r["probes"]["launch"].__setitem__("detail", "x" * 3000),
            "longer than 2000",
        )

    def test_unknown_evidence_field_is_rejected(self) -> None:
        self.rejectRecord(
            lambda r: r.__setitem__("sneaky", "field"), "unknown properties ['sneaky']"
        )

    def test_wrong_schema_version_is_rejected(self) -> None:
        self.rejectRecord(lambda r: r.__setitem__("schemaVersion", 2), "schemaVersion")

    def test_oversized_notes_in_the_matrix_is_rejected(self) -> None:
        self.rejectMatrix(
            lambda m: m["rows"][0].__setitem__("notes", "y" * 3000), "longer than 500"
        )


# ═══════════════════════════════════════════════════════════════════════════
# The hardened filesystem layer.
# ═══════════════════════════════════════════════════════════════════════════


class TestSafeFilesystem(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = Path(tempfile.mkdtemp(prefix="plt200-fs-"))
        self.addCleanup(shutil.rmtree, self.tmp, ignore_errors=True)

    def test_measure_file_returns_the_real_digest_and_size(self) -> None:
        target = self.tmp / "a.bin"
        target.write_bytes(b"hello")
        digest, size = safe_fs.measure_file(target, max_bytes=1024)
        self.assertEqual(digest, hashlib.sha256(b"hello").hexdigest())
        self.assertEqual(size, 5)

    def test_measure_file_refuses_oversized(self) -> None:
        target = self.tmp / "big.bin"
        target.write_bytes(b"x" * 100)
        with self.assertRaises(safe_fs.FileSecurityError):
            safe_fs.measure_file(target, max_bytes=10)

    def test_missing_file_is_refused(self) -> None:
        with self.assertRaises(safe_fs.FileSecurityError):
            safe_fs.lstat_checked(self.tmp / "absent")

    def test_directory_is_not_a_regular_file(self) -> None:
        with self.assertRaises(safe_fs.FileSecurityError):
            safe_fs.lstat_checked(self.tmp, expect="file")

    def test_resolve_under_accepts_a_plain_relative_path(self) -> None:
        self.assertEqual(
            safe_fs.resolve_under(self.tmp, "sub/dir/x.log"),
            self.tmp / "sub" / "dir" / "x.log",
        )

    def test_resolve_under_rejects_empty(self) -> None:
        with self.assertRaises(safe_fs.FileSecurityError):
            safe_fs.resolve_under(self.tmp, "")

    def test_resolve_under_rejects_nul_byte(self) -> None:
        with self.assertRaises(safe_fs.FileSecurityError):
            safe_fs.resolve_under(self.tmp, "a\x00b")

    def test_resolve_under_rejects_overlong(self) -> None:
        with self.assertRaises(safe_fs.FileSecurityError):
            safe_fs.resolve_under(self.tmp, "a" * 600)

    def test_resolve_under_rejects_folding_aliases(self) -> None:
        for alias in ("a//b", "./a/b", "a/./b"):
            with self.assertRaises(safe_fs.FileSecurityError, msg=alias):
                safe_fs.resolve_under(self.tmp, alias)

    def test_case_collision_key_folds_case_and_separators(self) -> None:
        self.assertEqual(
            safe_fs.case_collision_key("A\\B.LOG"), safe_fs.case_collision_key("a/b.log")
        )

    def test_bundle_file_count_is_bounded(self) -> None:
        for index in range(5):
            (self.tmp / f"f{index}.bin").write_bytes(b"x")
        with self.assertRaises(safe_fs.FileSecurityError):
            safe_fs.iter_bundle_files(
                self.tmp, max_files=2, max_depth=4, max_total_bytes=1024
            )

    def test_bundle_depth_is_bounded(self) -> None:
        deep = self.tmp
        for index in range(6):
            deep = deep / f"d{index}"
        deep.mkdir(parents=True)
        (deep / "x.bin").write_bytes(b"x")
        with self.assertRaises(safe_fs.FileSecurityError):
            safe_fs.iter_bundle_files(
                self.tmp, max_files=100, max_depth=2, max_total_bytes=1024
            )

    def test_bundle_total_size_is_bounded(self) -> None:
        (self.tmp / "a.bin").write_bytes(b"x" * 100)
        with self.assertRaises(safe_fs.FileSecurityError):
            safe_fs.iter_bundle_files(
                self.tmp, max_files=100, max_depth=4, max_total_bytes=10
            )


class TestLinkRejection(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = Path(tempfile.mkdtemp(prefix="plt200-link-"))
        self.addCleanup(shutil.rmtree, self.tmp, ignore_errors=True)
        self.outside = self.tmp / "outside.bin"
        self.outside.write_bytes(b"secret")
        self.root = self.tmp / "bundle"
        self.root.mkdir()

    def _make_symlink(self, link: Path, target: Path) -> None:
        try:
            os.symlink(target, link)
        except (OSError, NotImplementedError, AttributeError) as exc:
            self.skipTest(f"symlinks unavailable: {exc}")

    def test_symlinked_file_is_refused_by_lstat(self) -> None:
        link = self.root / "link.bin"
        self._make_symlink(link, self.outside)
        with self.assertRaises(safe_fs.FileSecurityError) as ctx:
            safe_fs.lstat_checked(link)
        self.assertIn("link/reparse", str(ctx.exception))

    def test_symlinked_file_is_refused_by_measure(self) -> None:
        link = self.root / "link.bin"
        self._make_symlink(link, self.outside)
        with self.assertRaises(safe_fs.FileSecurityError):
            safe_fs.measure_file(link, max_bytes=1024)

    def test_symlink_inside_the_bundle_is_refused_by_enumeration(self) -> None:
        link = self.root / "link.bin"
        self._make_symlink(link, self.outside)
        with self.assertRaises(safe_fs.FileSecurityError):
            safe_fs.iter_bundle_files(
                self.root, max_files=10, max_depth=4, max_total_bytes=1024
            )

    @unittest.skipIf(os.name != "nt", "junctions are a Windows construct")
    def test_junction_inside_the_bundle_is_refused(self) -> None:
        target = self.tmp / "target-dir"
        target.mkdir()
        (target / "x.bin").write_bytes(b"x")
        junction = self.root / "j"
        completed = subprocess.run(
            ["cmd", "/c", "mklink", "/J", str(junction), str(target)],
            capture_output=True,
            text=True,
        )
        if completed.returncode != 0:
            self.skipTest(f"cannot create a junction: {completed.stderr.strip()}")
        with self.assertRaises(safe_fs.FileSecurityError) as ctx:
            safe_fs.iter_bundle_files(
                self.root, max_files=10, max_depth=4, max_total_bytes=1024
            )
        self.assertIn("link/reparse", str(ctx.exception))


# ═══════════════════════════════════════════════════════════════════════════
# What ships in the repository right now.
# ═══════════════════════════════════════════════════════════════════════════


class TestShippedArtefacts(unittest.TestCase):
    MATRIX = REPO_ROOT / "docs" / "certification" / "support-matrix.json"
    EVIDENCE = REPO_ROOT / "docs" / "certification" / "evidence"
    LEDGER = (
        REPO_ROOT / "docs" / "readiness" / "work-items" / "20-platform-runtime-editor.json"
    )

    def test_shipped_matrix_parses_strictly(self) -> None:
        self.assertIsInstance(vc.load_strict_json(self.MATRIX), dict)

    def test_shipped_matrix_has_no_errors(self) -> None:
        self.assertEqual(vc.validate_matrix(vc.load_strict_json(self.MATRIX)), [])

    def test_shipped_matrix_declares_the_canonical_profile(self) -> None:
        self.assertEqual(vc.load_strict_json(self.MATRIX)["profile"], "stable-v1")

    def test_shipped_matrix_carries_both_canonical_rows(self) -> None:
        matrix = vc.load_strict_json(self.MATRIX)
        certifiable = {row["id"] for row in matrix["rows"] if row["tier"] in vc.CERTIFIABLE_TIERS}
        self.assertEqual(certifiable, {D3D11_ID, NULLRHI_ID})
        # OD-31: the self-hosted runner's integrated GPU is a second driver row,
        # declared experimental so it never enters a release claim.
        others = {row["id"]: row["tier"] for row in matrix["rows"] if row["id"] not in certifiable}
        self.assertEqual(others, {"win11-x64-msvc143-d3d11-amd-igpu": "experimental"})

    def test_shipped_matrix_is_unstamped(self) -> None:
        """Until a real collection stamps it, the matrix must fail closed."""
        self.assertEqual(vc.load_strict_json(self.MATRIX)["commitSha"], "0" * 40)

    def test_shipped_matrix_claims_no_certification(self) -> None:
        matrix = vc.load_strict_json(self.MATRIX)
        for row in matrix["rows"]:
            self.assertNotIn("certified row", row.get("notes", ""))

    def test_evidence_directory_holds_no_records_yet(self) -> None:
        self.assertEqual(vc.discover_evidence_files(self.EVIDENCE), [])

    def test_plt_200_is_still_open(self) -> None:
        ledger = vc.load_strict_json(self.LEDGER)
        item = next(i for i in ledger["workItems"] if i["id"] == "PLT-200")
        self.assertIn(item["status"], vc.OPEN_STATUSES)

    def test_ledger_evidence_paths_exist(self) -> None:
        ledger = vc.load_strict_json(self.LEDGER)
        item = next(i for i in ledger["workItems"] if i["id"] == "PLT-200")
        for entry in item.get("evidence", []):
            for relative in entry.get("paths", []):
                self.assertTrue(
                    (REPO_ROOT / relative).exists(), f"{relative} does not exist"
                )

    def test_ledger_evidence_paths_use_the_tracked_case(self) -> None:
        """`tools/` and `Tools/` are different directories on Linux."""
        ledger = vc.load_strict_json(self.LEDGER)
        item = next(i for i in ledger["workItems"] if i["id"] == "PLT-200")
        tracked = set(
            subprocess.run(
                ["git", "ls-files"],
                cwd=str(REPO_ROOT),
                capture_output=True,
                text=True,
                check=True,
            ).stdout.split()
        )
        for entry in item.get("evidence", []):
            for relative in entry.get("paths", []):
                if relative.endswith("/"):
                    continue
                self.assertIn(relative, tracked, f"{relative} is not a tracked path")


_ANCHORED_SELECTOR_RE = re.compile(r"^\^([A-Za-z0-9_]+)\$$")
_ADD_TEST_NAME_RE = re.compile(r"add_test\(\s*NAME\s+([A-Za-z0-9_]+)\s")


def _registered_ctest_names() -> set[str]:
    """Every literal `add_test(NAME ...)` in the test tree's CMakeLists."""
    text = (REPO_ROOT / "Tests" / "CMakeLists.txt").read_text(encoding="utf-8")
    return set(_ADD_TEST_NAME_RE.findall(text))


def _preset_configurations() -> tuple[set[str], dict[str, str]]:
    """Configure preset names, and build preset name -> its configuration."""
    presets = vc.load_strict_json(REPO_ROOT / "CMakePresets.json")
    configure = {preset["name"] for preset in presets["configurePresets"]}
    build = {
        preset["name"]: preset.get("configuration", "")
        for preset in presets.get("buildPresets", [])
    }
    return configure, build


def _flag_value(command: list[str], flag: str) -> str | None:
    if flag not in command:
        return None
    index = command.index(flag)
    return command[index + 1] if index + 1 < len(command) else ""


def _row_plan_errors(
    plan: dict[str, Any],
    row: dict[str, Any],
    test_names: set[str],
    configure_presets: set[str],
    build_presets: dict[str, str],
) -> list[str]:
    """Why a row plan could pass vacuously or run a command that does not exist."""
    errors: list[str] = []
    required = set(row["evidenceRequired"])
    probes = set(plan["probes"])
    uncovered = plan.get("uncoveredCategories", {})
    # collect_evidence.py --package-root measures dependency_closure against the
    # plan's declared dependencyClosure; an empty declaration measures nothing.
    if plan.get("dependencyClosure"):
        probes.add("dependency_closure")

    for name in sorted(probes - required):
        errors.append(f"probe {name!r} is not in the row's evidenceRequired")
    for name in sorted(set(uncovered) - required):
        errors.append(f"uncovered category {name!r} is not in the row's evidenceRequired")
    for name in sorted(probes & set(uncovered)):
        errors.append(f"category {name!r} is both probed and declared uncovered")
    for name in sorted(required - probes - set(uncovered)):
        errors.append(f"category {name!r} is neither probed nor declared uncovered")
    for name, reason in uncovered.items():
        if not isinstance(reason, str) or not reason.strip():
            errors.append(f"uncovered category {name!r} has no reason")
    if "provenance" in plan:
        errors.append("a row plan must take provenance from CI, not declare it")

    declared_level = plan.get("hostOverrides", {}).get("gpu", {}).get("featureLevel")
    if declared_level is not None and declared_level != row["gpu"]["featureLevel"]:
        errors.append(
            f"hostOverrides.gpu.featureLevel {declared_level!r} is not the row's "
            f"{row['gpu']['featureLevel']!r}"
        )

    for name, spec in sorted(plan["probes"].items()):
        command = spec["command"]
        if command[0] == "ctest":
            if "--no-tests=error" not in command:
                errors.append(f"probe {name!r}: ctest must pass --no-tests=error")
            selector = _flag_value(command, "-R")
            match = _ANCHORED_SELECTOR_RE.match(selector or "")
            if match is None:
                errors.append(f"probe {name!r}: -R selector {selector!r} is not ^Name$")
            elif match.group(1) not in test_names:
                errors.append(
                    f"probe {name!r}: -R selector {selector!r} names no add_test in "
                    "Tests/CMakeLists.txt"
                )
            test_dir = _flag_value(command, "--test-dir") or ""
            if not test_dir.startswith("build/") or test_dir[6:] not in configure_presets:
                errors.append(
                    f"probe {name!r}: --test-dir {test_dir!r} is not a configure preset's tree"
                )
            if not _flag_value(command, "-C"):
                errors.append(f"probe {name!r}: ctest must select a configuration with -C")
        elif command[0] == "cmake" and "--preset" in command:
            preset = _flag_value(command, "--preset") or ""
            if "--build" in command:
                if preset not in build_presets:
                    errors.append(f"probe {name!r}: build preset {preset!r} does not exist")
                elif _flag_value(command, "--config") not in (None, build_presets[preset]):
                    errors.append(
                        f"probe {name!r}: --config disagrees with build preset {preset!r}"
                    )
            elif preset not in configure_presets:
                errors.append(f"probe {name!r}: configure preset {preset!r} does not exist")
    return errors


class TestRowProbePlans(unittest.TestCase):
    """The collector plans for the two declared Windows rows run real commands."""

    PLANS = REPO_ROOT / "docs" / "certification" / "plans"
    MATRIX = REPO_ROOT / "docs" / "certification" / "support-matrix.json"

    def setUp(self) -> None:
        self.rows = {row["id"]: row for row in vc.load_strict_json(self.MATRIX)["rows"]}
        self.test_names = _registered_ctest_names()
        self.configure_presets, self.build_presets = _preset_configurations()

    def _plan(self, row_id: str) -> dict[str, Any]:
        return collector.load_plan(self.PLANS / f"{row_id}.json")

    def _errors(self, plan: dict[str, Any]) -> list[str]:
        return _row_plan_errors(
            plan,
            self.rows[plan["rowId"]],
            self.test_names,
            self.configure_presets,
            self.build_presets,
        )

    def test_every_declared_row_has_a_plan(self) -> None:
        for row_id in self.rows:
            self.assertTrue((self.PLANS / f"{row_id}.json").is_file(), row_id)

    def test_every_row_plan_names_its_own_row(self) -> None:
        for path in sorted(self.PLANS.glob("*.json")):
            if path.stem == "ci-selfcheck":
                continue
            self.assertIn(path.stem, self.rows, f"{path.name} names no matrix row")
            self.assertEqual(collector.load_plan(path)["rowId"], path.stem)

    def test_row_plans_load_through_the_collector(self) -> None:
        for row_id in self.rows:
            self.assertTrue(self._plan(row_id)["probes"], row_id)

    def test_row_plans_meet_the_contract(self) -> None:
        for row_id in self.rows:
            self.assertEqual(self._errors(self._plan(row_id)), [], row_id)

    def test_the_selector_parser_sees_the_real_registrations(self) -> None:
        """A parser that found nothing would make every selector check vacuous."""
        for name in ("NullRHI_Windows_FPSLifecycle", "FPSPackage_InstalledRuntime"):
            self.assertIn(name, self.test_names)

    def test_a_misspelt_selector_is_rejected(self) -> None:
        plan = copy.deepcopy(self._plan(NULLRHI_ID))
        command = plan["probes"]["launch"]["command"]
        command[command.index("-R") + 1] = "^NullRHI_Windows_FPSLifecycl$"
        self.assertIn(
            "probe 'launch': -R selector '^NullRHI_Windows_FPSLifecycl$' names no "
            "add_test in Tests/CMakeLists.txt",
            self._errors(plan),
        )

    def test_an_unanchored_selector_is_rejected(self) -> None:
        plan = copy.deepcopy(self._plan(D3D11_ID))
        command = plan["probes"]["save"]["command"]
        command[command.index("-R") + 1] = "FPSPackage"
        self.assertIn(
            "probe 'save': -R selector 'FPSPackage' is not ^Name$", self._errors(plan)
        )

    def test_a_ctest_probe_that_could_match_nothing_is_rejected(self) -> None:
        plan = copy.deepcopy(self._plan(D3D11_ID))
        plan["probes"]["content"]["command"].remove("--no-tests=error")
        self.assertIn(
            "probe 'content': ctest must pass --no-tests=error", self._errors(plan)
        )

    def test_an_unknown_preset_is_rejected(self) -> None:
        plan = copy.deepcopy(self._plan(NULLRHI_ID))
        command = plan["probes"]["build"]["command"]
        command[command.index("--preset") + 1] = "windows-shiping"
        self.assertIn(
            "probe 'build': build preset 'windows-shiping' does not exist",
            self._errors(plan),
        )

    def test_a_probe_outside_the_rows_evidence_is_rejected(self) -> None:
        plan = copy.deepcopy(self._plan(NULLRHI_ID))
        plan["probes"]["renderer"] = copy.deepcopy(plan["probes"]["launch"])
        self.assertIn(
            "probe 'renderer' is not in the row's evidenceRequired", self._errors(plan)
        )

    def test_a_silently_dropped_category_is_rejected(self) -> None:
        plan = copy.deepcopy(self._plan(D3D11_ID))
        del plan["uncoveredCategories"]["crash"]
        self.assertIn(
            "category 'crash' is neither probed nor declared uncovered", self._errors(plan)
        )

    CLOSURE = [{"name": "kernel32.dll", "version": "10.0.26100.1", "source": "system"}]

    def test_a_declared_closure_that_is_still_declared_uncovered_is_rejected(self) -> None:
        for row_id in (D3D11_ID, NULLRHI_ID):
            plan = copy.deepcopy(self._plan(row_id))
            plan["dependencyClosure"] = copy.deepcopy(self.CLOSURE)
            plan["uncoveredCategories"].setdefault("dependency_closure", "not measured yet")
            self.assertIn(
                "category 'dependency_closure' is both probed and declared uncovered",
                self._errors(plan),
                row_id,
            )

    def test_a_declared_closure_covers_the_dependency_closure_category(self) -> None:
        for row_id in (D3D11_ID, NULLRHI_ID):
            plan = copy.deepcopy(self._plan(row_id))
            plan["uncoveredCategories"].pop("dependency_closure", None)
            plan.pop("dependencyClosure", None)
            self.assertIn(
                "category 'dependency_closure' is neither probed nor declared uncovered",
                self._errors(plan),
                row_id,
            )
            plan["dependencyClosure"] = copy.deepcopy(self.CLOSURE)
            self.assertEqual(self._errors(plan), [], row_id)

    def test_an_empty_declared_closure_does_not_cover_the_category(self) -> None:
        plan = copy.deepcopy(self._plan(NULLRHI_ID))
        plan["uncoveredCategories"].pop("dependency_closure", None)
        plan["dependencyClosure"] = []
        self.assertIn(
            "category 'dependency_closure' is neither probed nor declared uncovered",
            self._errors(plan),
        )

    def test_windows_row_plans_declare_a_measured_closure(self) -> None:
        """PLT-200: each Windows row declares the closure its package walk measured.

        The declaration must name every platformRuntime library the authority
        requires for the row, carry versions the authority's patterns accept,
        and no longer list dependency_closure as uncovered.  Whether the names
        match the real package is proven by WindowsCertification_PackageDependencyClosure,
        which walks a freshly staged package against these plans.
        """
        for row_id in (D3D11_ID, NULLRHI_ID):
            plan = self._plan(row_id)
            declaration = pe_imports.parse_declaration(plan)
            self.assertTrue(declaration.closure, row_id)
            self.assertIn("sparkengine.exe", declaration.first_party, row_id)
            self.assertNotIn("dependency_closure", plan.get("uncoveredCategories", {}), row_id)
            declared = {entry["name"].casefold(): entry for entry in declaration.closure}
            for entry in AUTHORITY.document["platformRuntime"]:
                name = entry["name"].casefold()
                if row_id in entry["requiredForRows"]:
                    self.assertIn(name, declared, f"{row_id} omits required {name}")
                if name in declared:
                    self.assertEqual(declared[name]["source"], entry["source"], f"{row_id} {name}")
                    pattern = da.compile_version_pattern(entry)
                    self.assertIsNotNone(pattern, name)
                    self.assertRegex(declared[name]["version"], pattern, f"{row_id} {name}")


class TestLedgerConsistency(BundleTestCase):
    def _ledger(self, status: str) -> Path:
        path = self.tmp / "ledger.json"
        with open(path, "w", encoding="utf-8") as stream:
            json.dump(
                {"schemaVersion": 1, "workItems": [{"id": "PLT-200", "status": status}]},
                stream,
            )
        return path

    def test_an_open_item_is_consistent_with_no_certification(self) -> None:
        result = vc.ValidationResult()
        result.rows_checked = 2
        result.rows_failed = 2
        result.error("no evidence")
        self.assertEqual(vc.check_ledger_claim(self._ledger("open"), result), [])

    def test_a_completed_item_without_certification_is_rejected(self) -> None:
        result = vc.ValidationResult()
        result.rows_checked = 2
        result.rows_failed = 2
        result.error("no evidence")
        errors = vc.check_ledger_claim(self._ledger("complete"), result)
        self.assertTrue(errors)
        self.assertIn("certification did not pass", errors[0])

    def test_a_completed_item_with_certification_is_accepted(self) -> None:
        result = vc.ValidationResult(trusted_context=trusted())
        result.rows_checked = 2
        result.rows_certified = 2
        self.assertEqual(vc.check_ledger_claim(self._ledger("complete"), result), [])

    def test_a_ledger_without_plt_200_is_rejected(self) -> None:
        path = self.tmp / "empty-ledger.json"
        with open(path, "w", encoding="utf-8") as stream:
            json.dump({"schemaVersion": 1, "workItems": []}, stream)
        self.assertTrue(vc.check_ledger_claim(path, vc.ValidationResult()))


class TestValidationResult(unittest.TestCase):
    def test_a_result_with_no_rows_is_not_fully_certified(self) -> None:
        self.assertFalse(vc.ValidationResult().fully_certified)

    def test_a_result_with_errors_is_not_ok(self) -> None:
        result = vc.ValidationResult()
        result.error("boom")
        self.assertFalse(result.ok)
        self.assertFalse(result.fully_certified)

    def test_a_result_with_a_failed_row_is_not_fully_certified(self) -> None:
        result = vc.ValidationResult()
        result.rows_certified = 1
        result.rows_failed = 1
        self.assertFalse(result.fully_certified)

    def test_summary_lists_errors(self) -> None:
        result = vc.ValidationResult()
        result.error("boom")
        self.assertIn("boom", result.summary())


class TestCollectorHostMeasurement(unittest.TestCase):
    def test_msvc_without_toolset_identity_is_refused(self) -> None:
        banner = "Microsoft (R) C/C++ Optimizing Compiler Version 19.42.34435 for x64"
        command = [sys.executable, "-c", f"print({banner!r})"]

        # Remove only the toolset identity: clearing the whole environment
        # leaves Windows unable to start the banner process (no SYSTEMROOT),
        # which would be refused for the wrong reason.
        environment = {k: v for k, v in os.environ.items() if k.upper() != "VCTOOLSVERSION"}
        with patch.dict(os.environ, environment, clear=True):
            with self.assertRaises(collector.CollectionError) as raised:
                collector.measure_compiler(command, repo_root=REPO_ROOT)

        self.assertIn("VCToolsVersion", str(raised.exception))

    def _measure_msvc(self, cl_version: str, vctools_version: str) -> dict[str, str]:
        banner = f"Microsoft (R) C/C++ Optimizing Compiler Version {cl_version} for x64"
        command = [sys.executable, "-c", f"print({banner!r})"]
        with patch.dict(os.environ, {"VCToolsVersion": vctools_version}):
            return collector.measure_compiler(command, repo_root=REPO_ROOT)

    def test_msvc_toolset_is_derived_from_banner_and_vctools(self) -> None:
        for cl_version, vctools_version, toolset in (
            ("19.30.30705", "14.30.30705", "v143"),
            ("19.39.33523", "14.39.33519", "v143"),
            ("19.44.35207", "14.44.35207", "v143"),
            ("19.50.35717", "14.50.35717", "v145"),
        ):
            with self.subTest(cl=cl_version):
                measured = self._measure_msvc(cl_version, vctools_version)
                self.assertEqual(
                    {"id": "msvc", "version": cl_version, "toolset": toolset}, measured
                )

    def test_msvc_toolset_disagreeing_with_the_invoked_compiler_is_refused(self) -> None:
        for cl_version, vctools_version, needle in (
            ("19.44.35207", "14.42.34433", "expected VC tools 14.44"),
            ("19.44.35207", "14.50.35717", "different MSVC toolset families"),
            ("19.60.10000", "14.60.10000", "no known MSVC toolset family"),
            ("19.29.30159", "14.29.30133", "no known MSVC toolset family"),
            ("19.44.35207", "garbage", "not a dotted version"),
            ("19.44.35207", "15.44.35207", "major version 14"),
        ):
            with self.subTest(cl=cl_version, vctools=vctools_version):
                with self.assertRaises(collector.CollectionError) as raised:
                    self._measure_msvc(cl_version, vctools_version)
                self.assertIn(needle, str(raised.exception))

    def test_matrix_only_validation_checks_the_declared_toolset(self) -> None:
        matrix = json.loads(
            (REPO_ROOT / "docs" / "certification" / "support-matrix.json").read_text(
                encoding="utf-8"
            )
        )
        self.assertEqual([], vc.msvc_toolset_consistency(matrix["rows"][0]["compiler"], "row"))
        matrix["rows"][0]["compiler"]["version"] = "19.50.35717"
        errors = vc.validate_matrix(matrix)
        self.assertTrue(
            any("compiler 19.50.35717 is toolset v145, but 'v143' is declared" in e for e in errors),
            errors,
        )


# ═══════════════════════════════════════════════════════════════════════════
# The command line is a boundary too.
# ═══════════════════════════════════════════════════════════════════════════


class TestCli(unittest.TestCase):
    MATRIX = REPO_ROOT / "docs" / "certification" / "support-matrix.json"
    EVIDENCE = REPO_ROOT / "docs" / "certification" / "evidence"

    def test_matrix_only_passes_on_the_shipped_matrix(self) -> None:
        self.assertEqual(vc.main(["--matrix-only", "--matrix", str(self.MATRIX)]), 0)

    def test_matrix_only_fails_on_a_missing_file(self) -> None:
        self.assertEqual(
            vc.main(["--matrix-only", "--matrix", str(self.MATRIX.parent / "absent.json")]),
            1,
        )

    def test_full_run_without_a_commit_is_refused(self) -> None:
        self.assertEqual(
            vc.main(
                [
                    "--matrix", str(self.MATRIX),
                    "--evidence-dir", str(self.EVIDENCE),
                    "--artifact-root", str(self.EVIDENCE),
                    "--expect-collector-type", "ci",
                    "--expect-identity", IDENTITY,
                ]
            ),
            1,
        )

    def test_full_run_without_an_artifact_root_is_refused(self) -> None:
        self.assertEqual(
            vc.main(
                [
                    "--matrix", str(self.MATRIX),
                    "--evidence-dir", str(self.EVIDENCE),
                    "--commit", COMMIT,
                    "--expect-collector-type", "ci",
                    "--expect-identity", IDENTITY,
                    "--expect-repository", REPOSITORY,
                    "--expect-workflow", WORKFLOW,
                    "--expect-run-id", RUN_ID,
                    "--expect-run-attempt", "1",
                    "--expect-job", JOB_ID,
                ]
            ),
            1,
        )

    def test_manual_collector_needs_an_explicit_acknowledgement(self) -> None:
        self.assertEqual(
            vc.main(
                [
                    "--matrix", str(self.MATRIX),
                    "--evidence-dir", str(self.EVIDENCE),
                    "--artifact-root", str(self.EVIDENCE),
                    "--commit", COMMIT,
                    "--expect-collector-type", "manual",
                    "--expect-identity", "operator-nathan",
                ]
            ),
            1,
        )

    def test_max_age_hours_rejects_nan_on_the_command_line(self) -> None:
        with self.assertRaises(SystemExit):
            vc.build_parser().parse_args(["--max-age-hours", "nan"])

    def test_max_age_hours_rejects_a_negative_bound(self) -> None:
        with self.assertRaises(SystemExit):
            vc.build_parser().parse_args(["--max-age-hours", "-5"])

    def test_full_run_fails_closed_with_no_evidence(self) -> None:
        self.assertEqual(
            vc.main(
                [
                    "--matrix", str(self.MATRIX),
                    "--evidence-dir", str(self.EVIDENCE),
                    "--artifact-root", str(self.EVIDENCE),
                    "--commit", COMMIT,
                    "--expect-collector-type", "ci",
                    "--expect-identity", IDENTITY,
                    "--expect-repository", REPOSITORY,
                    "--expect-workflow", WORKFLOW,
                    "--expect-run-id", RUN_ID,
                    "--expect-run-attempt", "1",
                    "--expect-job", JOB_ID,
                ]
            ),
            1,
        )

    def test_require_certified_fails_with_no_evidence(self) -> None:
        self.assertEqual(
            vc.main(
                [
                    "--mode", "require-certified",
                    "--matrix", str(self.MATRIX),
                    "--evidence-dir", str(self.EVIDENCE),
                    "--artifact-root", str(self.EVIDENCE),
                    "--commit", COMMIT,
                    "--expect-collector-type", "ci",
                    "--expect-identity", IDENTITY,
                    "--expect-repository", REPOSITORY,
                    "--expect-workflow", WORKFLOW,
                    "--expect-run-id", RUN_ID,
                    "--expect-run-attempt", "1",
                    "--expect-job", JOB_ID,
                ]
            ),
            1,
        )

    def test_ledger_consistency_passes_while_plt_200_is_open(self) -> None:
        ledger = (
            REPO_ROOT / "docs" / "readiness" / "work-items"
            / "20-platform-runtime-editor.json"
        )
        self.assertEqual(
            vc.main(
                [
                    "--mode", "ledger-consistency",
                    "--matrix", str(self.MATRIX),
                    "--evidence-dir", str(self.EVIDENCE),
                    "--artifact-root", str(self.EVIDENCE),
                    "--ledger", str(ledger),
                    "--commit", COMMIT,
                    "--expect-collector-type", "ci",
                    "--expect-identity", IDENTITY,
                    "--expect-repository", REPOSITORY,
                    "--expect-workflow", WORKFLOW,
                    "--expect-run-id", RUN_ID,
                    "--expect-run-attempt", "1",
                    "--expect-job", JOB_ID,
                ]
            ),
            0,
        )


if __name__ == "__main__":
    unittest.main(verbosity=2)
