#!/usr/bin/env python3
"""Adversarial build-matrix tests using only synthetic strings and temporary copies."""

from __future__ import annotations

import copy
from contextlib import contextmanager
import hashlib
import json
import os
import re
import subprocess
import sys
import tempfile
import textwrap
import unittest
import uuid
from pathlib import Path
from typing import Any
from unittest import mock


REPO_ROOT = Path(__file__).resolve().parents[2]
TOOLS_ROOT = REPO_ROOT / "Tools" / "buildmatrix"
TEST_TEMP_ROOT = Path(os.environ.get("BUILD_MATRIX_TEST_TMPDIR", tempfile.gettempdir()))
sys.path.insert(0, str(TOOLS_ROOT))

import check_parity  # noqa: E402
import inventory  # noqa: E402


MSVC_TOOLCHAIN_PROVENANCE_CACHE_NAMES = (
    "SPARK_TOOLCHAIN_CXX_COMPILER",
    "SPARK_TOOLCHAIN_CXX_COMPILER_ID",
    "SPARK_TOOLCHAIN_CXX_COMPILER_VERSION",
    "SPARK_TOOLCHAIN_CXX_ARCHITECTURE",
    "SPARK_TOOLCHAIN_WINDOWS_SDK_VERSION",
)
MSVC_CXX_COMPILER_PATH = (
    "C:/Program Files/Microsoft Visual Studio/2022/Community/"
    "VC/Tools/MSVC/14.44.35207/bin/Hostx64/x64/cl.exe"
)


def synthetic_ci_context(commit: str = "0" * 40) -> dict[str, str]:
    return {
        "provider": "github-actions",
        "repository": "Krilliac/SparkEngine",
        "sourceCommit": commit,
        "runId": "120",
        "runAttempt": "1",
        "workflowRef": "Krilliac/SparkEngine/.github/workflows/build.yml@refs/heads/Working",
        "job": "build-windows-shipping",
        "runnerOs": "Windows",
    }


def synthetic_ci_environment(commit: str = "0" * 40) -> dict[str, str]:
    context = synthetic_ci_context(commit)
    return {
        "GITHUB_ACTIONS": "true",
        "GITHUB_REPOSITORY": context["repository"],
        "GITHUB_SHA": context["sourceCommit"],
        "GITHUB_RUN_ID": context["runId"],
        "GITHUB_RUN_ATTEMPT": context["runAttempt"],
        "GITHUB_WORKFLOW_REF": context["workflowRef"],
        "GITHUB_JOB": context["job"],
        "RUNNER_OS": context["runnerOs"],
    }


def finding_categories(findings: list[check_parity.Finding]) -> set[str]:
    return {finding.category for finding in findings}


def write_json(path: Path, value: Any) -> None:
    path.write_text(json.dumps(value, indent=2) + "\n", encoding="utf-8")


@contextmanager
def temporary_paths(*names: str):
    """Yield unique temporary files directly in a writable root (no tracked mutation)."""
    token = uuid.uuid4().hex
    paths = [TEST_TEMP_ROOT / f".build-matrix-{token}-{name}" for name in names]
    try:
        yield paths
    finally:
        for path in paths:
            path.unlink(missing_ok=True)


@contextmanager
def synthetic_capture_contract(build_directory: Path, profile: str = "windows-shipping"):
    """Bind a temporary reply tree to an explicit test-only capture plan.

    Production capture now requires the canonical repository build directory.
    Synthetic parser tests intentionally live in isolated temporary directories,
    so they must declare that substitution instead of weakening the production
    path check.
    """
    expected_build = build_directory.resolve()
    config = next(
        entry
        for entry in inventory.load_stable_profile()["buildConfigurations"]
        if entry["id"] == profile
    )

    def plan(supplied: Path, requested_profile: str, executable: Path):
        if requested_profile != profile or supplied.resolve() != expected_build:
            raise inventory.InventoryError("synthetic capture plan received an unexpected profile/build directory")
        source = REPO_ROOT.resolve()
        preset = str(config.get("preset", ""))
        if not preset:
            raise inventory.InventoryError("synthetic helper currently requires a preset-backed profile")
        return config, source, expected_build, [str(executable), "--fresh", "--preset", preset]

    with mock.patch.object(inventory, "_capture_plan", side_effect=plan):
        yield


class RepositoryInventoryTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.data = inventory.build_inventory()

    def test_inventory_is_byte_deterministic(self) -> None:
        self.assertEqual(
            inventory.render_inventory(inventory.build_inventory()),
            inventory.render_inventory(inventory.build_inventory()),
        )

    def test_canonical_products_are_profile_owned_and_service_free(self) -> None:
        products = self.data["profile"]["buildProducts"]
        targets = {product["target"] for product in products}
        self.assertIn("SparkGameFPS", targets)
        self.assertIn("spark_package_smoke", targets)
        self.assertIn("spark_package_module_header_smoke", targets)
        self.assertTrue(
            targets.isdisjoint(
                {"SparkDaemon", "SparkCollabServer", "SparkOrchestrator", "SparkServer", "SparkGateway"}
            )
        )
        self.assertTrue(all(product["applicability"] in {"required", "shared"} for product in products))

    def test_canonical_capability_union_is_exact(self) -> None:
        profile = self.data["profile"]
        actual = {
            capability
            for product in profile["buildProducts"]
            for capability in product["capabilityIds"]
        }
        self.assertEqual(actual, set(profile["includedCapabilityIds"]))
        self.assertEqual(
            {entry["id"]: entry["configuration"] for entry in profile["buildConfigurations"]},
            {
                "installed-sdk-consumer": "Release",
                "windows-shipping": "MinSizeRel",
                "windows-validation": "Release",
            },
        )

    def test_live_configures_are_expanded_per_matrix_leg_with_owners(self) -> None:
        configs = self.data["workflowCmakeConfigs"]
        # reproducibility-windows (BLD-100) configures windows-shipping twice.
        # golden-linux (CI-110), service-contract (NET-110) and build-macos-shipping
        # (PLT-220) each own one leg. TelemetrySpool (OPS-100A) reuses the
        # security-runtime configure instead of owning a second linux-shipping leg.
        # terrafront-multiclient (TF CI) owns one leg; visual-script-package
        # (ENG-200) configures the engine and its packager project.
        # The advisory PR lanes add 20 legs: persistence-integration (DATA-120,
        # Linux and Windows), package-consumer-linux and -windows (ASSET-220),
        # scripting-integration (ENG-200), prototype-module-kit (MOD-295),
        # module-FPS-package-windows (MOD-310/ENG-220: windows-shipping plus the
        # BUILD_TESTS=ON reconfigure of the same tree), module-FPS-singleplayer
        # (MOD-310), module-FPS-multiplayer (MOD-315), module-MMO-integration
        # (MOD-320), the six module package runs (MOD-330..MOD-380),
        # terrafront-migration and terrafront-recovery (TF-120) and
        # networking-disabled-contract (SEC-100).
        self.assertEqual(len(configs), 57)
        self.assertEqual(
            sorted({entry["job"] for entry in configs}),
            [
                "build-installer",
                "build-linux-asan",
                "build-linux-clang",
                "build-linux-gcc",
                "build-linux-mingw-wine",
                "build-linux-msan",
                "build-linux-tsan",
                "build-macos",
                "build-macos-shipping",
                "build-windows-shipping",
                "build-windows-vs2022",
                "build-windows-vs2026",
                "clang-tidy",
                "coverage",
                "experimental-module-lifecycle",
                "fuzz-policy",
                "golden-linux",
                "module-ARPG",
                "module-FPS-multiplayer",
                "module-FPS-package-windows",
                "module-FPS-singleplayer",
                "module-MMO-integration",
                "module-OpenWorld",
                "module-Platformer",
                "module-RPG",
                "module-RTS",
                "module-Racing",
                "network-integration",
                "network-security",
                "networking-disabled-contract",
                "package-consumer-linux",
                "package-consumer-windows",
                "persistence-integration",
                "prototype-module-kit",
                "reproducibility-windows",
                "scripting-integration",
                "security-runtime",
                "service-contract",
                "terrafront-migration",
                "terrafront-multiclient",
                "terrafront-recovery",
                "visual-script-package",
            ],
        )
        single_leg_presets = {
            job: [entry["preset"] for entry in configs if entry["job"] == job]
            for job in ("golden-linux", "service-contract", "network-security")
        }
        self.assertEqual(
            single_leg_presets,
            {
                "golden-linux": ["linux-gcc-release"],
                "service-contract": ["linux-shipping"],
                "network-security": ["linux-shipping"],
            },
        )
        # A matrix lane contributes one record per combination, so narrowing
        # `config: [Debug, Release]` to `[Debug]` removes a record outright.
        windows = [entry for entry in configs if entry["job"] == "build-windows-vs2022"]
        self.assertEqual(len(windows), 2)
        self.assertEqual(
            sorted(entry["matrix"]["config"] for entry in windows), ["Debug", "Release"]
        )
        self.assertTrue(all(entry["runnerOs"] == "windows" for entry in windows))
        self.assertTrue(windows[0]["fresh"])
        self.assertEqual(windows[0]["generator"], "Ninja Multi-Config")
        self.assertNotIn("architecture", windows[0])
        self.assertNotIn("toolset", windows[0])
        # Step names are read structurally, not by a fixed-indentation regex.
        installer = next(entry for entry in configs if entry["job"] == "build-installer")
        self.assertEqual(
            installer["step"], "Configure SparkBuild + SparkInstaller (standalone, no engine)"
        )
        self.assertEqual(installer["sourceDir"], "build-installer")
        self.assertEqual(installer["buildDir"], "build-installer/build")
        self.assertEqual(
            next(entry for entry in configs if entry["job"] == "coverage")["step"], "Configure"
        )

    def test_live_workflow_binds_builds_tests_and_gating(self) -> None:
        workflow = self.data["workflow"]
        self.assertEqual(workflow["pathFilteredEvents"], [])
        self.assertEqual(workflow["unresolvedInvocations"], [])
        summary = workflow["summary"]
        self.assertEqual(summary["jobCount"], len(workflow["jobs"]))
        self.assertEqual(
            summary["matrixLegCount"],
            sum(max(1, len(job["matrixCombinations"])) for job in workflow["jobs"]),
        )
        self.assertEqual(summary["buildMatrixInvocationCount"], len(workflow["buildMatrixInvocations"]))
        self.assertGreater(summary["buildCount"], 0)
        self.assertGreater(summary["testCount"], 0)
        self.assertIn("windows:Release", summary["builtOsConfigurationPairs"])
        self.assertIn("windows:Debug", summary["builtOsConfigurationPairs"])
        gating = {job["id"]: job["gating"] for job in workflow["jobs"]}
        self.assertEqual(gating["build-windows-vs2022"], "blocking")
        self.assertEqual(gating["build-linux-msan"], "advisory")
        self.assertEqual(gating["build-linux-mingw-wine"], "advisory")

    def test_current_debt_is_blocking_not_baseline_masked(self) -> None:
        report = check_parity.build_report(copy.deepcopy(self.data))
        self.assertEqual(report["state"], "blocked")
        self.assertGreater(report["errorCount"], 0)
        self.assertIn("configured-evidence-absent", {item["category"] for item in report["findings"]})

    def test_shipping_preset_enables_declared_editor(self) -> None:
        findings = check_parity.check_product_preset_activation(copy.deepcopy(self.data))
        editor = [finding for finding in findings if "SparkEditor" in finding.message]
        self.assertEqual(editor, [])

    def test_exact_checked_in_artifacts_are_valid_and_current(self) -> None:
        inventory_path = REPO_ROOT / "docs" / "readiness" / "build-matrix-inventory.json"
        report_path = REPO_ROOT / "docs" / "readiness" / "build-matrix-parity-findings.json"
        checked_inventory = json.loads(inventory_path.read_text(encoding="utf-8"))
        checked_report = json.loads(report_path.read_text(encoding="utf-8"))
        self.assertEqual(inventory_path.read_bytes(), inventory.render_inventory(self.data))
        self.assertEqual(report_path.read_bytes(), check_parity.render_report(check_parity.build_report(self.data)))
        self.assertEqual(checked_inventory["schemaVersion"], 3)
        self.assertEqual(checked_report["state"], "blocked")

    def test_analysis_does_not_mutate_tracked_files(self) -> None:
        command = ["git", "status", "--short", "--untracked-files=no"]
        before = subprocess.run(command, cwd=REPO_ROOT, check=True, capture_output=True).stdout
        inventory.build_inventory()
        check_parity.build_report(inventory.build_inventory())
        after = subprocess.run(command, cwd=REPO_ROOT, check=True, capture_output=True).stdout
        self.assertEqual(before, after)


class ProfileMutationTests(unittest.TestCase):
    def setUp(self) -> None:
        self.readiness = json.loads((REPO_ROOT / "docs" / "site" / "readiness.json").read_text(encoding="utf-8"))
        self.profile = next(profile for profile in self.readiness["releaseProfiles"] if profile["id"] == "stable-v1")

    def load_temp(self) -> dict[str, Any]:
        return inventory.load_stable_profile_data(copy.deepcopy(self.readiness))

    def test_missing_fps_product_is_rejected(self) -> None:
        self.profile["buildProducts"] = [
            product for product in self.profile["buildProducts"] if product["target"] != "SparkGameFPS"
        ]
        with self.assertRaisesRegex(inventory.InventoryError, "SparkGameFPS"):
            self.load_temp()

    def test_extra_nonprofile_service_is_rejected(self) -> None:
        self.profile["buildProducts"].append(
            {
                "target": "SparkServer",
                "kind": "executable",
                "buildProfile": "windows-shipping",
                "applicability": "required",
                "capabilityIds": ["services.production"],
                "requiredOptions": {"ENABLE_SERVER_PROCESSES": "ON"},
            }
        )
        with self.assertRaisesRegex(inventory.InventoryError, "out-of-profile|outside|exactly equal"):
            self.load_temp()

    def test_target_kind_change_is_blocking(self) -> None:
        data = inventory.build_inventory()
        mutated = copy.deepcopy(data)
        product = next(item for item in mutated["profile"]["buildProducts"] if item["target"] == "SparkGameFPS")
        product["kind"] = "executable"
        mutated["stableV1Products"] = copy.deepcopy(mutated["profile"]["buildProducts"])
        findings = check_parity.check_stable_v1_targets(
            mutated["cmakeTargets"], mutated["profile"]["buildProducts"]
        )
        self.assertIn("target-kind-mismatch", finding_categories(findings))

    def test_applicable_option_mismatch_blocks_unless_explicitly_outside(self) -> None:
        cmake = [{"name": "ONLY_ROOT", "default": True}]
        required = check_parity.check_sparkbuild_vs_cmake(cmake, [])
        outside = check_parity.check_sparkbuild_vs_cmake(
            cmake,
            [],
            [{"name": "ONLY_ROOT", "applicability": "outside", "reason": "experimental backend"}],
        )
        self.assertEqual(required[0].severity, "error")
        self.assertEqual(outside[0].severity, "warning")


class CMakeParserTests(unittest.TestCase):
    def parse_options(self, text: str) -> list[dict[str, Any]]:
        return inventory.extract_cmake_options_text(text, "synthetic/CMakeLists.txt")

    def test_case_omitted_default_and_locations_are_preserved(self) -> None:
        declarations = self.parse_options(
            'OpTiOn(MixedCase "mixed command" on)\noption(NO_DEFAULT "omitted")\n'
        )
        by_name = {entry["name"]: entry for entry in declarations}
        self.assertEqual(by_name["MixedCase"]["default"], "ON")
        self.assertEqual(by_name["MixedCase"]["line"], 1)
        self.assertEqual(by_name["NO_DEFAULT"]["default"], "OFF")
        self.assertEqual(by_name["NO_DEFAULT"]["line"], 2)
        self.assertTrue(all(entry["file"].endswith("CMakeLists.txt") for entry in declarations))

    def test_mutually_exclusive_conditionals_are_not_duplicates(self) -> None:
        declarations = self.parse_options(
            textwrap.dedent(
                """\
                if(WIN32)
                  option(PLATFORM_FEATURE "Windows" ON)
                else()
                  option(PLATFORM_FEATURE "Other" OFF)
                endif()
                """
            )
        )
        self.assertEqual(len(declarations), 2)
        self.assertEqual(check_parity.check_duplicate_options(declarations), [])
        effective = inventory.effective_cmake_options(declarations)
        self.assertEqual(effective[0]["activeDeclarationCount"], 1)
        self.assertIs(effective[0]["default"], True)

    def test_overlapping_duplicate_declarations_are_blocking(self) -> None:
        declarations = self.parse_options(
            'option(DUP "first" ON)\noption(DUP "second" OFF)\n'
        )
        findings = check_parity.check_duplicate_options(declarations)
        self.assertEqual(finding_categories(findings), {"duplicate-option"})
        self.assertIn(":1", findings[0].detail)
        self.assertIn(":2", findings[0].detail)

    def test_escaped_literal_quotes_do_not_hide_command_terminator(self) -> None:
        declarations = self.parse_options(
            'target_compile_definitions(app PRIVATE VERSION=\\"${PROJECT_VERSION}\\")\n'
            'option(AFTER_ESCAPED_QUOTES "still visible" ON)\n'
        )
        self.assertEqual([entry["name"] for entry in declarations], ["AFTER_ESCAPED_QUOTES"])


WORKFLOW_ENVELOPE = """name: synthetic
on:
  push:
    branches: [ Working ]
jobs:
"""


def workflow_document(jobs_body: str, runner: str = "ubuntu-24.04") -> str:
    """Wrap synthetic job bodies in a complete, valid workflow document.

    The analyzer refuses a document with no trigger block and cannot resolve a
    run block's shell without a runner, because both are exactly the shapes a
    weakened workflow would present.
    """
    lines: list[str] = []
    for line in textwrap.dedent(jobs_body).splitlines():
        if not line.strip():
            continue
        lines.append("  " + line)
        if line and not line[0].isspace() and line.rstrip().endswith(":"):
            lines.append(f"    runs-on: {runner}")
    return WORKFLOW_ENVELOPE + "\n".join(lines) + "\n"


class WorkflowParserTests(unittest.TestCase):
    def parse(self, text: str, runner: str = "ubuntu-24.04") -> list[dict[str, Any]]:
        return inventory.extract_workflow_cmake_configs_text(workflow_document(text, runner))

    def test_multiline_fresh_source_binary_preset_and_folded_forms(self) -> None:
        data = self.parse(
            textwrap.dedent(
                """\
                  multiline:
                    steps:
                    - name: Backslash
                      run: |
                        cmake -B build \\
                          -S . \\
                          -DENABLE_EDITOR=ON
                  fresh:
                    steps:
                    - name: Fresh
                      run: cmake --fresh -S source -Bout -G Ninja
                  preset:
                    steps:
                    - name: Preset
                      run: cmake --preset=windows-shipping
                  folded:
                    steps:
                    - name: Folded
                      run: >-
                        cmake -S package
                        -B package-build
                        -DSPARK_EXPECTED_ENGINE_VERSION=1.0
                """
            )
        )
        self.assertEqual(len(data), 4)
        self.assertEqual([entry["job"] for entry in data], ["multiline", "fresh", "preset", "folded"])
        self.assertEqual(data[0]["options"], {"ENABLE_EDITOR": "ON"})
        self.assertEqual(data[1]["buildDir"], "out")
        self.assertEqual(data[2]["preset"], "windows-shipping")
        self.assertEqual(data[3]["sourceDir"], "package")

    def test_quoted_inline_run_and_separated_cache_assignment(self) -> None:
        data = self.parse(
            textwrap.dedent(
                """\
                  quoted:
                    steps:
                    - name: Quoted
                      run: "cmake -S . -B build -D ENABLE_EDITOR=ON"
                """
            )
        )
        self.assertEqual(len(data), 1)
        self.assertEqual(data[0]["options"], {"ENABLE_EDITOR": "ON"})

    def test_duplicate_configures_are_preserved_not_deduplicated(self) -> None:
        data = self.parse(
            textwrap.dedent(
                """\
                  duplicate:
                    steps:
                    - name: Both
                      run: |
                        cmake -B build -S .
                        cmake -B build -S .
                """
            )
        )
        self.assertEqual(len(data), 2)
        self.assertEqual(data[0]["job"], "duplicate")
        self.assertEqual([entry["commandIndex"] for entry in data], [0, 1])
        without_position = [
            {key: value for key, value in entry.items() if key != "commandIndex"}
            for entry in data
        ]
        self.assertEqual(without_position[0], without_position[1])

    def test_unparsed_configure_looking_command_fails_closed(self) -> None:
        with self.assertRaisesRegex(inventory.InventoryError, "unparsed"):
            self.parse(
                textwrap.dedent(
                    """\
                      bad:
                        steps:
                        - name: Hidden
                          run: echo cmake -B build -S .
                    """
                )
            )


class PresetAndCodemodelTests(unittest.TestCase):
    def test_inventory_codemodel_accepts_release_preset_alias(self) -> None:
        parsed = inventory._parse_codemodel_args(
            [
                "windows-shipping=build/windows-shipping",
                "windows-release=build/windows-release",
                "installed-sdk-consumer=build/installed-sdk-consumer",
            ]
        )
        self.assertEqual(
            parsed,
            {
                "windows-shipping": Path("build/windows-shipping"),
                "windows-validation": Path("build/windows-release"),
                "installed-sdk-consumer": Path("build/installed-sdk-consumer"),
            },
        )

    def test_inventory_codemodel_rejects_alias_collision(self) -> None:
        with self.assertRaisesRegex(inventory.InventoryError, "same profile"):
            inventory._parse_codemodel_args(
                [
                    "windows-release=build/windows-release",
                    "windows-validation=build/windows-validation",
                ]
            )

    def test_preset_capture_configure_is_fresh(self) -> None:
        executable = Path("C:/cmake.exe")

        _, _, _, argv = inventory._capture_plan(
            (REPO_ROOT / "build" / "windows-shipping").resolve(),
            "windows-shipping",
            executable,
        )

        self.assertEqual(
            argv,
            [str(executable), "--fresh", "--preset", "windows-shipping"],
        )

    def test_inherited_shipping_values_are_resolved(self) -> None:
        presets = {
            "configurePresets": [
                {
                    "name": "base",
                    "hidden": True,
                    "cacheVariables": {
                        "SPARK_STRICT_DEPS": "ON",
                        "STRIP_DEBUG_SYMBOLS": "ON",
                        "CMAKE_BUILD_TYPE": "MinSizeRel",
                        "ENABLE_PROFILING": "OFF",
                        "ENABLE_CONSOLE_IN_SHIPPING": "OFF",
                        "ENABLE_DEVCOMMANDS_IN_SHIPPING": "OFF",
                        "BUILD_TESTS": "OFF",
                    },
                },
                {
                    "name": "windows-shipping",
                    "inherits": "base",
                    "cacheVariables": {"SPARK_NATIVE_ARCH": "OFF"},
                },
            ],
            "buildPresets": [],
            "testPresets": [],
        }
        resolved = inventory.resolve_configure_preset(presets, "windows-shipping")
        self.assertEqual(
            resolved["cacheVariables"],
            {
                "SPARK_STRICT_DEPS": "ON",
                "SPARK_NATIVE_ARCH": "OFF",
                "STRIP_DEBUG_SYMBOLS": "ON",
                "CMAKE_BUILD_TYPE": "MinSizeRel",
                "ENABLE_PROFILING": "OFF",
                "ENABLE_CONSOLE_IN_SHIPPING": "OFF",
                "ENABLE_DEVCOMMANDS_IN_SHIPPING": "OFF",
                "BUILD_TESTS": "OFF",
            },
        )
        self.assertEqual(check_parity.check_shipping_preset_options(presets), [])

    def test_missing_shipping_preset_is_blocking(self) -> None:
        findings = check_parity.check_shipping_preset_options(
            {"configurePresets": [], "buildPresets": [], "testPresets": []}
        )
        self.assertEqual(finding_categories(findings), {"missing-shipping-preset"})
        self.assertEqual(findings[0].severity, "error")

    def test_shipping_preset_requires_debug_symbol_stripping(self) -> None:
        presets = inventory.extract_cmake_presets()
        shipping = next(
            entry for entry in presets["configurePresets"] if entry["name"] == "windows-shipping"
        )
        shipping["cacheVariables"]["STRIP_DEBUG_SYMBOLS"] = "OFF"

        findings = check_parity.check_shipping_preset_options(presets)

        self.assertEqual(finding_categories(findings), {"shipping-preset-option"})
        self.assertEqual(findings[0].severity, "error")
        self.assertIn("STRIP_DEBUG_SYMBOLS=ON", findings[0].message)

    def test_every_canonical_preset_must_resolve(self) -> None:
        data = inventory.build_inventory()
        mutated = copy.deepcopy(data)
        mutated["cmakePresets"]["configurePresets"] = [
            preset
            for preset in mutated["cmakePresets"]["configurePresets"]
            if preset["name"] != "windows-release"
        ]
        findings = check_parity.check_profile_presets(mutated)
        self.assertTrue(any("windows-validation" in finding.message for finding in findings))

    def test_every_source_tree_configuration_must_bind_to_a_matching_build_preset(self) -> None:
        data = inventory.build_inventory()
        mutated = copy.deepcopy(data)
        mutated["cmakePresets"]["buildPresets"] = [
            preset
            for preset in mutated["cmakePresets"]["buildPresets"]
            if preset["name"] != "windows-shipping"
        ]

        findings = check_parity.check_profile_presets(mutated)

        self.assertTrue(any("windows-shipping" in finding.message for finding in findings))
        self.assertTrue(any(finding.category == "profile-build-preset-invalid" for finding in findings))

    def test_build_matrix_profile_ids_are_not_misclassified_as_preset_names(self) -> None:
        data = inventory.build_inventory()
        findings = check_parity.check_workflow_adoption(data)
        phantom_presets = [
            finding.message
            for finding in findings
            if finding.category == "workflow-phantom-preset"
        ]
        self.assertFalse(any("windows-validation" in message for message in phantom_presets))
        self.assertFalse(any("installed-sdk-consumer" in message for message in phantom_presets))

    def test_codemodel_available_evidence_extracts_exact_kind(self) -> None:
        build_directory = (TEST_TEMP_ROOT / "synthetic-build").resolve()
        evidence = inventory.parse_codemodel_targets(
            "windows-shipping",
            {
                "configurations": [
                    {
                        "name": "MinSizeRel",
                        "targets": [
                            {
                                "name": "SparkEngine",
                                "id": "SparkEngine::@synthetic",
                                "jsonFile": "target.json",
                            }
                        ],
                    }
                ]
            },
            {
                "target.json": {
                    "name": "SparkEngine",
                    "id": "SparkEngine::@synthetic",
                    "type": "EXECUTABLE",
                    "nameOnDisk": "SparkEngine.exe",
                    "artifacts": [{"path": "bin/MinSizeRel/SparkEngine.exe"}],
                }
            },
            build_directory,
        )
        self.assertEqual(evidence["status"], "available")
        self.assertEqual(
            evidence["targets"],
            [
                {
                    "target": "SparkEngine",
                    "id": "SparkEngine::@synthetic",
                    "kind": "executable",
                    "configuration": "MinSizeRel",
                    "artifactState": "declared-not-built",
                    "nameOnDisk": "SparkEngine.exe",
                    "artifacts": [
                        (build_directory / "bin/MinSizeRel/SparkEngine.exe").as_posix()
                    ],
                }
            ],
        )

    def test_codemodel_rejects_two_targets_claiming_one_artifact(self) -> None:
        build_directory = (TEST_TEMP_ROOT / "synthetic-shared-artifact").resolve()
        codemodel = {
            "configurations": [{
                "name": "MinSizeRel",
                "targets": [
                    {"name": "First", "id": "First::@synthetic", "jsonFile": "first.json"},
                    {"name": "Second", "id": "Second::@synthetic", "jsonFile": "second.json"},
                ],
            }]
        }
        for second_path in (
            "bin/MinSizeRel/shared.exe",
            "BIN/MINSIZEREL/SHARED.EXE",
        ):
            with self.subTest(second_path=second_path):
                target_documents = {
                    "first.json": {
                        "name": "First",
                        "id": "First::@synthetic",
                        "type": "EXECUTABLE",
                        "nameOnDisk": "shared.exe",
                        "artifacts": [{"path": "bin/MinSizeRel/shared.exe"}],
                    },
                    "second.json": {
                        "name": "Second",
                        "id": "Second::@synthetic",
                        "type": "EXECUTABLE",
                        "nameOnDisk": "shared.exe",
                        "artifacts": [{"path": second_path}],
                    },
                }

                with self.assertRaisesRegex(inventory.InventoryError, "claimed by multiple targets"):
                    inventory.parse_codemodel_targets(
                        "windows-shipping", codemodel, target_documents, build_directory
                    )

    def test_codemodel_allows_one_path_in_distinct_configurations(self) -> None:
        build_directory = (TEST_TEMP_ROOT / "synthetic-multiconfig-shared-path").resolve()
        codemodel = {
            "configurations": [
                {
                    "name": "Debug",
                    "targets": [{
                        "name": "DebugOwner",
                        "id": "DebugOwner::@synthetic",
                        "jsonFile": "debug.json",
                    }],
                },
                {
                    "name": "MinSizeRel",
                    "targets": [{
                        "name": "ShippingOwner",
                        "id": "ShippingOwner::@synthetic",
                        "jsonFile": "shipping.json",
                    }],
                },
            ]
        }
        documents = {
            name: {
                "name": target,
                "id": f"{target}::@synthetic",
                "type": "EXECUTABLE",
                "nameOnDisk": "shared.exe",
                "artifacts": [{"path": "bin/shared.exe"}],
            }
            for name, target in (
                ("debug.json", "DebugOwner"),
                ("shipping.json", "ShippingOwner"),
            )
        }

        evidence = inventory.parse_codemodel_targets(
            "windows-shipping", codemodel, documents, build_directory
        )

        self.assertEqual([item["target"] for item in evidence["targets"]], ["ShippingOwner"])

    def test_codemodel_rejects_case_variant_duplicate_within_one_target(self) -> None:
        build_directory = (TEST_TEMP_ROOT / "synthetic-case-duplicate").resolve()
        codemodel = {
            "configurations": [{
                "name": "MinSizeRel",
                "targets": [{
                    "name": "SparkEngine",
                    "id": "SparkEngine::@synthetic",
                    "jsonFile": "target.json",
                }],
            }]
        }
        target = {
            "target.json": {
                "name": "SparkEngine",
                "id": "SparkEngine::@synthetic",
                "type": "EXECUTABLE",
                "nameOnDisk": "SparkEngine.exe",
                "artifacts": [
                    {"path": "bin/MinSizeRel/SparkEngine.exe"},
                    {"path": "BIN/MINSIZEREL/SPARKENGINE.EXE"},
                ],
            }
        }

        with self.assertRaisesRegex(inventory.InventoryError, "repeats artifact"):
            inventory.parse_codemodel_targets(
                "windows-shipping", codemodel, target, build_directory
            )

    def test_codemodel_utility_is_recorded_without_artifact_identity(self) -> None:
        evidence = inventory.parse_codemodel_targets(
            "windows-shipping",
            {
                "configurations": [
                    {
                        "name": "MinSizeRel",
                        "targets": [
                            {
                                "name": "maintenance",
                                "id": "maintenance::@synthetic",
                                "jsonFile": "utility.json",
                            }
                        ],
                    }
                ]
            },
            {
                "utility.json": {
                    "name": "maintenance",
                    "id": "maintenance::@synthetic",
                    "type": "UTILITY",
                }
            },
            Path("C:/synthetic-build"),
        )
        self.assertEqual(
            evidence["targets"],
            [
                {
                    "target": "maintenance",
                    "id": "maintenance::@synthetic",
                    "kind": "utility",
                    "configuration": "MinSizeRel",
                    "artifactState": "declared-not-built",
                    "nameOnDisk": "",
                    "artifacts": [],
                }
            ],
        )

    def test_codemodel_imported_dependency_is_not_a_configured_product(self) -> None:
        evidence = inventory.parse_codemodel_targets(
            "windows-validation",
            {
                "configurations": [{
                    "name": "Release",
                    "targets": [{
                        "name": "OpenGL::GL",
                        "id": "OpenGL::GL::@imported",
                        "jsonFile": "opengl.json",
                    }],
                }]
            },
            {
                "opengl.json": {
                    "abstract": True,
                    "codemodelVersion": {"major": 2, "minor": 11},
                    "name": "OpenGL::GL",
                    "id": "OpenGL::GL::@imported",
                    "imported": True,
                    "local": True,
                    "paths": {"build": ".", "source": "."},
                    "sources": [],
                    "type": "UNKNOWN_LIBRARY",
                }
            },
            Path("C:/synthetic-build"),
        )
        self.assertEqual(evidence["targets"], [])

    def test_codemodel_imported_marker_fails_closed(self) -> None:
        reference = {
            "name": "Imported::Probe",
            "id": "Imported::Probe::@synthetic",
            "jsonFile": "imported.json",
        }
        codemodel = {"configurations": [{"name": "Release", "targets": [reference]}]}
        for marker in (None, 1, "yes"):
            with self.subTest(marker=marker):
                with self.assertRaisesRegex(inventory.InventoryError, "invalid imported marker"):
                    inventory.parse_codemodel_targets(
                        "windows-validation",
                        codemodel,
                        {
                            "imported.json": {
                                "name": "Imported::Probe",
                                "id": "Imported::Probe::@synthetic",
                                "type": "UNKNOWN_LIBRARY",
                                "imported": marker,
                            }
                        },
                        Path("C:/synthetic-build"),
                    )

    def test_codemodel_explicit_nonimported_marker_remains_a_configured_product(self) -> None:
        evidence = inventory.parse_codemodel_targets(
            "windows-validation",
            {
                "configurations": [{
                    "name": "Release",
                    "targets": [{
                        "name": "LocalProbe",
                        "id": "LocalProbe::@synthetic",
                        "jsonFile": "local.json",
                    }],
                }]
            },
            {
                "local.json": {
                    "name": "LocalProbe",
                    "id": "LocalProbe::@synthetic",
                    "type": "STATIC_LIBRARY",
                    "imported": False,
                    "nameOnDisk": "LocalProbe.lib",
                    "artifacts": [{"path": "lib/Release/LocalProbe.lib"}],
                }
            },
            Path("C:/synthetic-build"),
        )
        self.assertEqual([target["target"] for target in evidence["targets"]], ["LocalProbe"])

    def test_multiconfig_generator_utilities_are_validated_then_omitted(self) -> None:
        build_directory = (TEST_TEMP_ROOT / "synthetic-multiconfig").resolve()
        configurations = ["Debug", "Release", "MinSizeRel", "RelWithDebInfo"]
        target_documents: dict[str, dict[str, Any]] = {}
        codemodel_configurations: list[dict[str, Any]] = []
        product_id = "SparkEngine::@synthetic"
        generator_ids = ("ALL_BUILD::@root", "ALL_BUILD::@subdir", "ZERO_CHECK::@root")
        for configuration in configurations:
            references: list[dict[str, str]] = []
            product_file = f"SparkEngine-{configuration}.json"
            target_documents[product_file] = {
                "name": "SparkEngine",
                "id": product_id,
                "type": "EXECUTABLE",
                "nameOnDisk": "SparkEngine.exe",
                "artifacts": [{"path": f"bin/{configuration}/SparkEngine.exe"}],
            }
            references.append({"name": "SparkEngine", "id": product_id, "jsonFile": product_file})
            for offset, generator_id in enumerate(generator_ids):
                name = "ZERO_CHECK" if generator_id.startswith("ZERO_CHECK") else "ALL_BUILD"
                target_file = f"generator-{offset}-{configuration}.json"
                target_documents[target_file] = {
                    "name": name,
                    "id": generator_id,
                    "type": "UTILITY",
                    "isGeneratorProvided": True,
                    "sources": [],
                }
                references.append({"name": name, "id": generator_id, "jsonFile": target_file})
            codemodel_configurations.append({"name": configuration, "targets": references})

        evidence = inventory.parse_codemodel_targets(
            "windows-shipping",
            {"configurations": codemodel_configurations},
            target_documents,
            build_directory,
        )
        self.assertEqual(len(evidence["targets"]), 1)
        self.assertEqual(evidence["targets"][0]["target"], "SparkEngine")
        self.assertEqual(evidence["targets"][0]["configuration"], "MinSizeRel")
        self.assertEqual(
            evidence["targets"][0]["artifacts"],
            [(build_directory / "bin/MinSizeRel/SparkEngine.exe").as_posix()],
        )

    def test_generator_classification_is_name_independent(self) -> None:
        evidence = inventory.parse_codemodel_targets(
            "windows-shipping",
            {
                "configurations": [{
                    "name": "MinSizeRel",
                    "targets": [
                        {
                            "name": "CMAKE_PLUMBING",
                            "id": "CMAKE_PLUMBING::@synthetic",
                            "jsonFile": "generated.json",
                        },
                        {
                            "name": "ALL_BUILD",
                            "id": "ALL_BUILD::@user",
                            "jsonFile": "user.json",
                        },
                    ],
                }]
            },
            {
                "generated.json": {
                    "name": "CMAKE_PLUMBING",
                    "id": "CMAKE_PLUMBING::@synthetic",
                    "type": "UTILITY",
                    "isGeneratorProvided": True,
                },
                "user.json": {
                    "name": "ALL_BUILD",
                    "id": "ALL_BUILD::@user",
                    "type": "UTILITY",
                },
            },
            (TEST_TEMP_ROOT / "synthetic-name-independence").resolve(),
        )
        self.assertEqual([target["target"] for target in evidence["targets"]], ["ALL_BUILD"])

    def test_noncanonical_configuration_target_is_still_validated(self) -> None:
        with self.assertRaisesRegex(inventory.InventoryError, "unsupported codemodel target type"):
            inventory.parse_codemodel_targets(
                "windows-shipping",
                {
                    "configurations": [
                        {
                            "name": "MinSizeRel",
                            "targets": [{
                                "name": "SparkEngine",
                                "id": "SparkEngine::@synthetic",
                                "jsonFile": "shipping.json",
                            }],
                        },
                        {
                            "name": "Debug",
                            "targets": [{
                                "name": "DebugOnly",
                                "id": "DebugOnly::@synthetic",
                                "jsonFile": "debug.json",
                            }],
                        },
                    ]
                },
                {
                    "shipping.json": {
                        "name": "SparkEngine",
                        "id": "SparkEngine::@synthetic",
                        "type": "EXECUTABLE",
                        "nameOnDisk": "SparkEngine.exe",
                        "artifacts": [{"path": "bin/MinSizeRel/SparkEngine.exe"}],
                    },
                    "debug.json": {
                        "name": "DebugOnly",
                        "id": "DebugOnly::@synthetic",
                        "type": "FUTURE_TARGET",
                    },
                },
                (TEST_TEMP_ROOT / "synthetic-noncanonical").resolve(),
            )

    def test_cross_config_target_type_and_generator_classification_must_be_stable(self) -> None:
        shared_id = "stable::@synthetic"
        base_documents = {
            "shipping.json": {
                "name": "Stable",
                "id": shared_id,
                "type": "EXECUTABLE",
                "nameOnDisk": "Stable.exe",
                "artifacts": [{"path": "bin/MinSizeRel/Stable.exe"}],
            },
            "debug.json": {
                "name": "Stable",
                "id": shared_id,
                "type": "STATIC_LIBRARY",
                "nameOnDisk": "Stable.lib",
                "artifacts": [{"path": "bin/Debug/Stable.lib"}],
            },
        }
        codemodel = {
            "configurations": [
                {
                    "name": "MinSizeRel",
                    "targets": [{"name": "Stable", "id": shared_id, "jsonFile": "shipping.json"}],
                },
                {
                    "name": "Debug",
                    "targets": [{"name": "Stable", "id": shared_id, "jsonFile": "debug.json"}],
                },
            ]
        }
        with self.assertRaisesRegex(inventory.InventoryError, "identifies inconsistent targets"):
            inventory.parse_codemodel_targets(
                "windows-shipping",
                codemodel,
                base_documents,
                (TEST_TEMP_ROOT / "synthetic-semantics").resolve(),
            )

        generator_documents = copy.deepcopy(base_documents)
        generator_documents["debug.json"] = {
            "name": "Stable",
            "id": shared_id,
            "type": "UTILITY",
            "isGeneratorProvided": True,
        }
        with self.assertRaisesRegex(inventory.InventoryError, "identifies inconsistent targets"):
            inventory.parse_codemodel_targets(
                "windows-shipping",
                codemodel,
                generator_documents,
                (TEST_TEMP_ROOT / "synthetic-semantics").resolve(),
            )

        imported_codemodel = {
            "configurations": [
                {
                    "name": "Release",
                    "targets": [{"name": "Stable", "id": shared_id, "jsonFile": "local.json"}],
                },
                {
                    "name": "Debug",
                    "targets": [{"name": "Stable", "id": shared_id, "jsonFile": "imported.json"}],
                },
            ]
        }
        imported_documents = {
            "local.json": {
                "name": "Stable",
                "id": shared_id,
                "type": "UNKNOWN_LIBRARY",
                "nameOnDisk": "Stable.lib",
                "artifacts": [{"path": "bin/Release/Stable.lib"}],
            },
            "imported.json": {
                "name": "Stable",
                "id": shared_id,
                "type": "UNKNOWN_LIBRARY",
                "imported": True,
            },
        }
        with self.assertRaisesRegex(inventory.InventoryError, "identifies inconsistent targets"):
            inventory.parse_codemodel_targets(
                "windows-validation",
                imported_codemodel,
                imported_documents,
                (TEST_TEMP_ROOT / "synthetic-imported-semantics").resolve(),
            )

    def test_generator_marker_and_linked_identity_fields_fail_closed(self) -> None:
        reference = {
            "name": "ALL_BUILD",
            "id": "ALL_BUILD::@synthetic",
            "jsonFile": "generator.json",
        }
        codemodel = {"configurations": [{"name": "MinSizeRel", "targets": [reference]}]}
        for marker in (None, False, 1, "yes"):
            with self.subTest(marker=marker):
                with self.assertRaisesRegex(inventory.InventoryError, "invalid isGeneratorProvided"):
                    inventory.parse_codemodel_targets(
                        "windows-shipping",
                        codemodel,
                        {
                            "generator.json": {
                                "name": "ALL_BUILD",
                                "id": "ALL_BUILD::@synthetic",
                                "type": "UTILITY",
                                "isGeneratorProvided": marker,
                            }
                        },
                        Path("C:/synthetic-build"),
                    )

        for field in ("nameOnDisk", "artifacts"):
            with self.subTest(field=field):
                document = {
                    "name": "ALL_BUILD",
                    "id": "ALL_BUILD::@synthetic",
                    "type": "UTILITY",
                    "isGeneratorProvided": True,
                    field: None,
                }
                with self.assertRaisesRegex(inventory.InventoryError, "linked artifact identity"):
                    inventory.parse_codemodel_targets(
                        "windows-shipping",
                        codemodel,
                        {"generator.json": document},
                        Path("C:/synthetic-build"),
                    )

    def test_generator_provided_product_is_rejected(self) -> None:
        with self.assertRaisesRegex(inventory.InventoryError, "not a utility"):
            inventory.parse_codemodel_targets(
                "windows-shipping",
                {
                    "configurations": [{
                        "name": "MinSizeRel",
                        "targets": [{
                            "name": "SparkEngine",
                            "id": "SparkEngine::@synthetic",
                            "jsonFile": "target.json",
                        }],
                    }]
                },
                {
                    "target.json": {
                        "name": "SparkEngine",
                        "id": "SparkEngine::@synthetic",
                        "type": "EXECUTABLE",
                        "isGeneratorProvided": True,
                        "nameOnDisk": "SparkEngine.exe",
                        "artifacts": [{"path": "bin/MinSizeRel/SparkEngine.exe"}],
                    }
                },
                Path("C:/synthetic-build"),
            )

    def test_missing_canonical_codemodel_configuration_is_rejected(self) -> None:
        with self.assertRaisesRegex(inventory.InventoryError, "omits canonical configuration"):
            inventory.parse_codemodel_targets(
                "windows-shipping",
                {"configurations": [{"name": "Debug", "targets": []}]},
                {},
                Path("C:/synthetic-build"),
            )

    def test_unknown_codemodel_target_type_remains_fail_closed(self) -> None:
        with self.assertRaisesRegex(inventory.InventoryError, "unsupported codemodel target type"):
            inventory.parse_codemodel_targets(
                "windows-shipping",
                {
                    "configurations": [
                        {
                            "name": "MinSizeRel",
                            "targets": [
                                {
                                    "name": "future",
                                    "id": "future::@synthetic",
                                    "jsonFile": "future.json",
                                }
                            ],
                        }
                    ]
                },
                {
                    "future.json": {
                        "name": "future",
                        "id": "future::@synthetic",
                        "type": "FUTURE_TARGET",
                    }
                },
                Path("C:/synthetic-build"),
            )

    def test_windows_product_name_must_match_cmake_target_type(self) -> None:
        with self.assertRaisesRegex(inventory.InventoryError, "inconsistent with STATIC_LIBRARY"):
            inventory.parse_codemodel_targets(
                "windows-shipping",
                {
                    "configurations": [
                        {
                            "name": "MinSizeRel",
                            "targets": [
                                {
                                    "name": "SparkEngine",
                                    "id": "SparkEngine::@synthetic",
                                    "jsonFile": "target.json",
                                }
                            ],
                        }
                    ]
                },
                {
                    "target.json": {
                        "name": "SparkEngine",
                        "id": "SparkEngine::@synthetic",
                        "type": "STATIC_LIBRARY",
                        "nameOnDisk": "SparkEngine.exe",
                        "artifacts": [{"path": "bin/MinSizeRel/SparkEngine.exe"}],
                    }
                },
                Path("C:/synthetic-build"),
            )

    def test_one_codemodel_id_cannot_identify_two_targets(self) -> None:
        shared_id = "shared::@synthetic"
        with self.assertRaisesRegex(inventory.InventoryError, "identifies inconsistent targets"):
            inventory.parse_codemodel_targets(
                "windows-shipping",
                {
                    "configurations": [
                        {
                            "name": "MinSizeRel",
                            "targets": [{"name": "One", "id": shared_id, "jsonFile": "one.json"}],
                        },
                        {
                            "name": "Debug",
                            "targets": [{"name": "Two", "id": shared_id, "jsonFile": "two.json"}],
                        },
                    ]
                },
                {
                    "one.json": {
                        "name": "One",
                        "id": shared_id,
                        "type": "EXECUTABLE",
                        "nameOnDisk": "One.exe",
                        "artifacts": [{"path": "bin/MinSizeRel/One.exe"}],
                    },
                    "two.json": {
                        "name": "Two",
                        "id": shared_id,
                        "type": "EXECUTABLE",
                        "nameOnDisk": "Two.exe",
                        "artifacts": [{"path": "bin/MinSizeRel/Two.exe"}],
                    },
                },
                Path("C:/synthetic-build"),
            )

    def test_one_configuration_cannot_repeat_a_target_id(self) -> None:
        shared_id = "shared::@synthetic"
        with self.assertRaisesRegex(inventory.InventoryError, "repeats target id"):
            inventory.parse_codemodel_targets(
                "windows-shipping",
                {
                    "configurations": [{
                        "name": "MinSizeRel",
                        "targets": [
                            {"name": "One", "id": shared_id, "jsonFile": "one.json"},
                            {"name": "One", "id": shared_id, "jsonFile": "duplicate.json"},
                        ],
                    }]
                },
                {
                    "one.json": {
                        "name": "One",
                        "id": shared_id,
                        "type": "EXECUTABLE",
                        "nameOnDisk": "One.exe",
                        "artifacts": [{"path": "bin/MinSizeRel/One.exe"}],
                    },
                    "duplicate.json": {
                        "name": "One",
                        "id": shared_id,
                        "type": "EXECUTABLE",
                        "nameOnDisk": "One.exe",
                        "artifacts": [{"path": "bin/MinSizeRel/One.exe"}],
                    },
                },
                Path("C:/synthetic-build"),
            )

    def test_absent_codemodel_is_explicit_and_blocking(self) -> None:
        missing = TEST_TEMP_ROOT / f".build-matrix-nonexistent-{uuid.uuid4().hex}"
        evidence = inventory.extract_codemodel_targets(missing, "windows-shipping")
        self.assertEqual(evidence["profile"], "windows-shipping")
        self.assertEqual(evidence["status"], "absent")
        self.assertEqual(evidence["targets"], [])
        self.assertIn("evidenceDirectory", evidence)
        data = inventory.build_inventory()
        findings = check_parity.check_configured_targets(data)
        self.assertIn("configured-evidence-absent", finding_categories(findings))

    def test_wrong_codemodel_configuration_cannot_satisfy_profile(self) -> None:
        data = inventory.build_inventory()
        mutated = copy.deepcopy(data)
        evidence = next(
            entry for entry in mutated["configuredTargetEvidence"] if entry["profile"] == "windows-validation"
        )
        evidence.update(
            {
                "status": "available",
                "targets": [
                    {"target": "SparkTests", "kind": "executable", "configuration": "Debug"}
                ],
            }
        )
        findings = check_parity.check_configured_targets(mutated)
        missing = [finding for finding in findings if "SparkTests" in finding.message]
        self.assertEqual(len(missing), 1)
        self.assertIn("Release", missing[0].message)


class RecordedWindowsPathTests(unittest.TestCase):
    """Windows producer evidence has the same meaning on a Linux verifier."""

    def artifact_data(self, artifact: str) -> dict[str, Any]:
        return {
            "profile": {
                "supportedHosts": ["Windows 11 x64"],
                "buildConfigurations": [{"id": "shipping", "configuration": "MinSizeRel"}],
                "buildProducts": [{
                    "target": "Game", "kind": "executable", "buildProfile": "shipping",
                    "applicability": "required",
                }],
            },
            "configuredTargetEvidence": [{
                "profile": "shipping", "status": "available", "buildDirectory": "D:/repo/build",
                "targets": [{
                    "target": "Game", "configuration": "MinSizeRel", "kind": "executable",
                    "id": "Game::fixture", "nameOnDisk": "Game.exe",
                    "artifacts": [artifact], "artifactState": "declared-not-built",
                }],
            }],
        }

    def test_windows_artifacts_accept_both_separators_and_case(self) -> None:
        for artifact in ("D:/repo/build/bin/Game.exe", r"d:\REPO\build\bin\Game.exe"):
            with self.subTest(artifact=artifact):
                self.assertEqual(check_parity.check_configured_targets(self.artifact_data(artifact)), [])

    def test_windows_artifacts_reject_relative_foreign_and_escaping_paths(self) -> None:
        for artifact in (
            "bin/Game.exe", "D:bin/Game.exe", "E:/repo/build/bin/Game.exe",
            "D:/repo/build-other/Game.exe", "D:/repo/build/../Game.exe",
            r"D:\repo\build\..\Game.exe", "/repo/build/Game.exe",
        ):
            with self.subTest(artifact=artifact):
                findings = check_parity.check_configured_targets(self.artifact_data(artifact))
                self.assertIn("configured-target-artifact-mismatch", finding_categories(findings))

    def test_installed_consumer_windows_paths_match_recorded_cache(self) -> None:
        data = {
            "repository": {"root": r"D:\repo", "commit": "0" * 40, "clean": True},
            "cmakePresets": {}, "cmakeTargets": [],
            "profile": {"buildConfigurations": [{
                "id": "consumer", "purpose": "installed-sdk-consumer",
                "sourceDirectory": "Tests/PackageSmoke", "buildDirectory": "build/consumer",
                "packageDirectory": "stage/lib/cmake/SparkEngine", "expectedEngineVersion": "1.0.0",
            }]},
            "configuredTargetEvidence": [{
                "profile": "consumer", "status": "available", "targets": [],
                "sourceDirectory": "D:/repo/Tests/PackageSmoke", "buildDirectory": "D:/repo/build/consumer",
                "evidenceDirectory": r"D:\repo\build\consumer",
                "generator": "Ninja", "architecture": "", "toolset": "",
                "cacheVariables": {
                    "CMAKE_GENERATOR": "Ninja", "CMAKE_GENERATOR_PLATFORM": "", "CMAKE_GENERATOR_TOOLSET": "",
                    "CMAKE_HOME_DIRECTORY": r"D:\repo\Tests\PackageSmoke",
                    "SparkEngine_DIR": "D:/repo/stage/lib/cmake/SparkEngine",
                    "SPARK_EXPECTED_ENGINE_VERSION": "1.0.0",
                },
            }],
        }
        findings = check_parity.check_codemodel_provenance(data)
        path_findings = [item for item in findings if item.category in {
            "codemodel-source-mismatch", "codemodel-build-dir-mismatch", "codemodel-cache-mismatch",
            "codemodel-evidence-dir-mismatch",
        }]
        self.assertEqual(path_findings, [])


class CommandLineContractTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.data = inventory.build_inventory()
        cls.report = check_parity.build_report(cls.data)

    def invoke(self, *arguments: str) -> subprocess.CompletedProcess[str]:
        return subprocess.run(
            [sys.executable, str(TOOLS_ROOT / "check_parity.py"), *arguments],
            cwd=REPO_ROOT,
            text=True,
            capture_output=True,
            check=False,
        )

    def invoke_inventory(self, *arguments: str) -> subprocess.CompletedProcess[str]:
        return subprocess.run(
            [sys.executable, str(TOOLS_ROOT / "inventory.py"), *arguments],
            cwd=REPO_ROOT,
            text=True,
            capture_output=True,
            check=False,
        )

    def test_exact_reviewed_baseline_stays_red_with_exit_one(self) -> None:
        with temporary_paths("inventory.json", "baseline.json") as paths:
            inv_path, baseline_path = paths
            write_json(inv_path, self.data)
            baseline_path.write_bytes(check_parity.render_report(self.report))
            result = self.invoke("--inventory", str(inv_path), "--baseline", str(baseline_path))
        self.assertEqual(result.returncode, check_parity.EXIT_FINDINGS)
        self.assertEqual(json.loads(result.stdout)["state"], "blocked")
        self.assertIn("REVIEWED FINDINGS", result.stderr)

    def test_new_drift_and_malformed_baseline_use_exit_two(self) -> None:
        with temporary_paths("inventory.json", "drift.json", "malformed.json") as paths:
            inv_path, drift_path, malformed_path = paths
            write_json(inv_path, self.data)
            drift = copy.deepcopy(self.report)
            drift["warningCount"] += 1
            drift_path.write_bytes(check_parity.render_report(drift))
            malformed_path.write_text("{", encoding="utf-8")
            drift_result = self.invoke("--inventory", str(inv_path), "--baseline", str(drift_path))
            malformed_result = self.invoke("--inventory", str(inv_path), "--baseline", str(malformed_path))
        self.assertEqual(drift_result.returncode, check_parity.EXIT_BASELINE_DRIFT)
        self.assertEqual(malformed_result.returncode, check_parity.EXIT_BASELINE_DRIFT)
        json.loads(drift_result.stdout)
        json.loads(malformed_result.stdout)

    def test_tool_input_crash_uses_exit_three_and_json_stdout(self) -> None:
        with temporary_paths("bad-inventory.json") as paths:
            bad = paths[0]
            bad.write_text("{}\n", encoding="utf-8")
            result = self.invoke("--inventory", str(bad))
        self.assertEqual(result.returncode, check_parity.EXIT_INTERNAL)
        self.assertEqual(json.loads(result.stdout)["state"], "internal-error")
        self.assertIn("INTERNAL ERROR", result.stderr)

    def test_output_cannot_alias_an_authoritative_input(self) -> None:
        with temporary_paths("inventory.json") as paths:
            inv_path = paths[0]
            original = inventory.render_inventory(self.data)
            inv_path.write_bytes(original)
            result = self.invoke("--inventory", str(inv_path), "--output", str(inv_path))
            after = inv_path.read_bytes()
        self.assertEqual(result.returncode, check_parity.EXIT_INTERNAL)
        self.assertEqual(after, original)
        self.assertEqual(json.loads(result.stdout)["state"], "internal-error")

    def test_inventory_output_cannot_overwrite_its_checked_baseline(self) -> None:
        with temporary_paths("inventory.json") as paths:
            path = paths[0]
            original = b"reviewed baseline sentinel\n"
            path.write_bytes(original)
            result = self.invoke_inventory("--output", str(path), "--check", str(path))
            after = path.read_bytes()
        self.assertEqual(result.returncode, check_parity.EXIT_INTERNAL)
        self.assertEqual(after, original)
        self.assertEqual(json.loads(result.stdout)["state"], "internal-error")


class WorkflowEnforcementTests(unittest.TestCase):
    def test_cached_cmake_builds_reassert_authoritative_engine_version(self) -> None:
        """A restored CMakeCache must not preserve a superseded source version."""
        workflow_path = REPO_ROOT / ".github" / "workflows" / "build.yml"
        document = inventory.workflow_tool.parse_workflow_yaml(
            workflow_path.read_text(encoding="utf-8")
        )
        cached_jobs = []
        for job_id, job in document["jobs"].items():
            steps = job.get("steps", []) if isinstance(job, dict) else []
            if any(
                isinstance(step, dict)
                and step.get("name") == "Restore build directory"
                for step in steps
            ):
                cached_jobs.append((job_id, steps))

        # build-linux-mingw-wine stopped restoring a build tree (ccache covers it), so it no longer
        # carries a restored CMakeCache that would need the version reasserted.
        self.assertGreaterEqual(len(cached_jobs), 7)
        for job_id, steps in cached_jobs:
            with self.subTest(job=job_id):
                configure_runs = [
                    str(step.get("run", ""))
                    for step in steps
                    if isinstance(step, dict)
                    and "cmake -B build" in str(step.get("run", ""))
                ]
                self.assertTrue(configure_runs, "cached job must configure its build tree")
                configure = "\n".join(configure_runs)
                self.assertIn("spark_engine_version=", configure)
                self.assertIn(
                    '-DSPARK_ENGINE_VERSION="$spark_engine_version"',
                    configure,
                )

    def test_workflow_compares_uploads_and_enforces_without_or_echo(self) -> None:
        text = (REPO_ROOT / ".github" / "workflows" / "build.yml").read_text(encoding="utf-8")
        self.assertNotIn("check_parity.py || echo", text)
        self.assertIn("--baseline docs/readiness/build-matrix-parity-findings.json", text)
        self.assertIn("build-matrix-inventory.json", text)
        self.assertIn("actions/upload-artifact", text)
        self.assertIn("Record build-matrix evidence", text)

    def test_build_matrix_installed_sdk_consumer_executes_its_runtime_smoke(self) -> None:
        text = (REPO_ROOT / ".github" / "workflows" / "build.yml").read_text(encoding="utf-8")
        start = text.index("- name: Configure and build the installed SDK consumer lane")
        end = text.index("- name: Capture installed SDK consumer provenance", start)
        step = text[start:end].replace("\\\n          ", "")
        self.assertIn(
            "ctest --test-dir build/installed-sdk-consumer -C Release "
            "--output-on-failure --no-tests=error",
            step,
        )

    def test_all_executable_ctest_invocations_fail_closed(self) -> None:
        ctest_word = re.compile(
            r"(?<![A-Za-z0-9_.-])ctest(?:\.exe)?(?=$|[\s()\"';&|])",
            re.IGNORECASE,
        )

        def is_ctest_token(token: str) -> bool:
            candidate = token.strip("$()")
            return re.split(r"[\\/]", candidate)[-1].lower() in {
                "ctest",
                "ctest.exe",
            }

        def executable_ctest_commands(script: str) -> list[list[str]]:
            commands: list[list[str]] = []
            pending = ""
            heredoc_end = ""
            for raw_line in script.splitlines():
                stripped = raw_line.strip()
                if heredoc_end:
                    if stripped == heredoc_end:
                        heredoc_end = ""
                    continue
                if not stripped or stripped.startswith("#"):
                    continue

                heredoc = re.search(r"<<-?\s*['\"]?([A-Za-z_][A-Za-z0-9_]*)['\"]?", stripped)
                if heredoc:
                    heredoc_end = heredoc.group(1)
                    stripped = stripped[: heredoc.start()].rstrip()
                    if not stripped:
                        continue

                pending = f"{pending} {stripped}".strip()
                if stripped.endswith(("\\", "`", "^")):
                    pending = pending[:-1].rstrip()
                    continue

                if not ctest_word.search(pending):
                    pending = ""
                    continue

                tokens = inventory.workflow_tool.shell_tokens(pending)
                for segment in inventory.workflow_tool.split_segments(tokens):
                    command_words = [
                        index
                        for index, token in enumerate(segment)
                        if is_ctest_token(token)
                    ]
                    for command_index, token_index in enumerate(command_words):
                        end = (
                            command_words[command_index + 1]
                            if command_index + 1 < len(command_words)
                            else len(segment)
                        )
                        commands.append(segment[token_index:end])
                pending = ""
            return commands

        self.assertEqual(
            executable_ctest_commands(
                "cat > CMakeLists.txt <<'EOF'\nctest --output-on-failure\nEOF\n"
                "ctest --output-on-failure --no-tests=error\n"
            ),
            [["ctest", "--output-on-failure", "--no-tests=error"]],
        )

        hostile_forms = (
            "if ctest --output-on-failure; then echo ok; fi",
            "env CTEST_OUTPUT_ON_FAILURE=1 ctest --output-on-failure",
            "(ctest --output-on-failure)",
            "! ctest --output-on-failure",
            "time ctest --output-on-failure",
            "ctest; echo reached",
            "ctest&&echo reached",
            "echo --no-tests=error $(ctest --output-on-failure)",
        )
        for script in hostile_forms:
            with self.subTest(script=script):
                self.assertEqual(len(executable_ctest_commands(script)), 1)

        nested = executable_ctest_commands(
            "echo --no-tests=error $(ctest --output-on-failure)"
        )[0]
        self.assertNotIn(
            "--no-tests=error",
            {token.strip("()") for token in nested},
        )

        missing: set[str] = set()
        for workflow_name in ("build.yml", "release.yml"):
            workflow_path = REPO_ROOT / ".github" / "workflows" / workflow_name
            document = inventory.workflow_tool.parse_workflow_yaml(
                workflow_path.read_text(encoding="utf-8")
            )
            invocation_count = 0
            for job_name, job in document.get("jobs", {}).items():
                if not isinstance(job, dict):
                    continue
                for step in job.get("steps", []):
                    if not isinstance(step, dict) or not isinstance(step.get("run"), str):
                        continue
                    commands = executable_ctest_commands(step["run"])
                    invocation_count += len(commands)
                    for command in commands:
                        normalized = {token.strip("()") for token in command}
                        if "--no-tests=error" not in normalized:
                            missing.add(
                                f"{workflow_name}:{job_name}/{step.get('name', '<unnamed>')}: "
                                + " ".join(command)
                            )
            self.assertGreater(
                invocation_count,
                0,
                f"{workflow_name}: expected at least one executable ctest invocation",
            )

        self.assertEqual(
            missing,
            set(),
            "Every executable workflow ctest invocation must include --no-tests=error:\n"
            + "\n".join(sorted(missing)),
        )

    def test_build_matrix_work_item_remains_in_progress_and_blocking(self) -> None:
        data = json.loads(
            (REPO_ROOT / "docs" / "readiness" / "work-items" / "00-truth-ci-release.json").read_text(
                encoding="utf-8"
            )
        )
        item = next(entry for entry in data["workItems"] if entry["id"] == "CI-120")
        self.assertEqual(item["status"], "in-progress")
        self.assertTrue(item["blocking"])

    def test_build_matrix_producer_budget_covers_owned_rebuilds(self) -> None:
        record = workflow_record(LIVE_WORKFLOW)
        shipping = next(
            job for job in record["jobs"] if job["id"] == "build-windows-shipping"
        )
        self.assertEqual(shipping["timeoutMinutes"], 240)

    def test_fps_lifecycle_is_forced_into_windows_release_evidence(self) -> None:
        workflow_path = REPO_ROOT / ".github" / "workflows" / "build.yml"
        workflow_text = workflow_path.read_text(encoding="utf-8")
        document = inventory.workflow_tool.parse_workflow_yaml(workflow_text)
        job = document["jobs"]["build-windows-vs2022"]
        self.assertIs(job["strategy"]["fail-fast"], False)

        run_steps = {
            step.get("name"): step.get("run", "")
            for step in job["steps"]
            if isinstance(step, dict)
        }
        self.assertIn("-DBUILD_GAME_MODULES=ON", run_steps["Configure CMake (VS 2022 / v143)"])
        release_tests = run_steps["Run Tests"]
        self.assertIn("set -euo pipefail", release_tests)
        self.assertIn("--output-junit ctest-junit.xml", release_tests)
        self.assertNotIn("--output-junit build/ctest-junit.xml", release_tests)
        self.assertIn("ModuleProfileLifecycle_SparkGameFPS_D3D11", release_tests)
        self.assertIn("count == 1", release_tests)

    def test_linux_compiler_matrices_preserve_all_configuration_evidence(self) -> None:
        workflow_path = REPO_ROOT / ".github" / "workflows" / "build.yml"
        workflow_text = workflow_path.read_text(encoding="utf-8")
        document = inventory.workflow_tool.parse_workflow_yaml(workflow_text)

        for job_id in ("build-linux-gcc", "build-linux-clang"):
            with self.subTest(job=job_id):
                self.assertIs(document["jobs"][job_id]["strategy"]["fail-fast"], False)



# ===========================================================================
# Adversarial regressions: one test per confirmed false green.
#
# Each of these failed to be detected before the build-matrix repair. They exist to
# make the specific weakening visible, so re-introducing it turns a test red
# rather than producing identical "clean" evidence.
# ===========================================================================


BS = chr(92)
BACKTICK = chr(96)


def workflow_record(text: str) -> dict[str, Any]:
    return inventory.extract_workflow_record_text(text, "synthetic/build.yml")


LIVE_WORKFLOW = (REPO_ROOT / ".github" / "workflows" / "build.yml").read_text(encoding="utf-8")


def workflow_fingerprint(text: str) -> str:
    return json.dumps(workflow_record(text), sort_keys=True)


class WorkflowWeakeningTests(unittest.TestCase):
    """A weakened workflow must not produce the evidence of a strong one."""

    def assert_weakening_is_visible(self, mutated: str, label: str) -> dict[str, Any]:
        self.assertNotEqual(mutated, LIVE_WORKFLOW, f"{label}: mutation did not apply")
        self.assertNotEqual(
            workflow_fingerprint(mutated),
            workflow_fingerprint(LIVE_WORKFLOW),
            f"{label}: weakened workflow produced identical evidence",
        )
        return workflow_record(mutated)

    def test_ubuntu_only_runner_is_visible(self) -> None:
        mutated = LIVE_WORKFLOW.replace("    runs-on: windows-2022", "    runs-on: ubuntu-24.04", 1)
        record = self.assert_weakening_is_visible(mutated, "windows -> ubuntu")
        job = next(item for item in record["jobs"] if item["id"] == "build-windows-vs2022")
        self.assertEqual(job["runnerOsClasses"], ["linux"])

    def test_debug_only_matrix_loses_a_leg(self) -> None:
        mutated = LIVE_WORKFLOW.replace("        config: [Debug, Release]", "        config: [Debug]", 1)
        record = self.assert_weakening_is_visible(mutated, "Debug+Release -> Debug")
        self.assertLess(
            record["summary"]["matrixLegCount"],
            workflow_record(LIVE_WORKFLOW)["summary"]["matrixLegCount"],
        )
        narrowed = next(item for item in record["jobs"] if item["id"] == "build-windows-vs2022")
        self.assertEqual([entry["config"] for entry in narrowed["matrixCombinations"]], ["Debug"])
        self.assertEqual(
            len([item for item in record["buildInvocations"] if item["job"] == "build-windows-vs2022"]), 1
        )

    def test_if_false_job_stops_being_blocking(self) -> None:
        mutated = LIVE_WORKFLOW.replace(
            "  build-windows-vs2022:\n", "  build-windows-vs2022:\n    if: false\n", 1
        )
        record = self.assert_weakening_is_visible(mutated, "if: false")
        job = next(item for item in record["jobs"] if item["id"] == "build-windows-vs2022")
        self.assertIs(job["if"], False)
        self.assertEqual(job["gating"], "conditional")

    def test_continue_on_error_job_becomes_advisory(self) -> None:
        mutated = LIVE_WORKFLOW.replace(
            "  build-windows-vs2022:\n", "  build-windows-vs2022:\n    continue-on-error: true\n", 1
        )
        record = self.assert_weakening_is_visible(mutated, "continue-on-error")
        job = next(item for item in record["jobs"] if item["id"] == "build-windows-vs2022")
        self.assertEqual(job["gating"], "advisory")

    def test_added_path_filter_is_visible_and_blocking(self) -> None:
        mutated = LIVE_WORKFLOW.replace(
            "  push:\n    branches:", "  push:\n    paths-ignore: [ '**' ]\n    branches:", 1
        )
        record = self.assert_weakening_is_visible(mutated, "paths-ignore")
        self.assertEqual(record["pathFilteredEvents"], ["push"])
        data = copy.deepcopy(inventory.build_inventory())
        data["workflow"] = record
        findings = check_parity.check_workflow_semantics(data)
        filtered = [item for item in findings if item.category == "workflow-path-filter"]
        self.assertEqual(len(filtered), 1)
        self.assertEqual(filtered[0].severity, "error")

    def test_live_workflow_has_no_path_filter(self) -> None:
        # The blocking coverage above is only meaningful while the real
        # workflow is genuinely unfiltered.
        self.assertEqual(workflow_record(LIVE_WORKFLOW)["pathFilteredEvents"], [])

    def test_building_one_target_differs_from_building_all(self) -> None:
        mutated = LIVE_WORKFLOW.replace(
            "cmake --build build --config ${{ matrix.config }} --parallel",
            "cmake --build build --config ${{ matrix.config }} --target SparkTests --parallel",
            1,
        )
        record = self.assert_weakening_is_visible(mutated, "build one target")
        self.assertLess(
            record["summary"]["buildAllTargetCount"],
            workflow_record(LIVE_WORKFLOW)["summary"]["buildAllTargetCount"],
        )

    def test_canonical_preset_override_cannot_satisfy_a_profile(self) -> None:
        mutated = LIVE_WORKFLOW.replace(
            "cmake --preset windows-shipping",
            "cmake --preset windows-shipping -DBUILD_GAME_MODULES=OFF",
            1,
        )
        record = self.assert_weakening_is_visible(mutated, "canonical preset override")
        data = copy.deepcopy(inventory.build_inventory())
        data["workflow"] = record

        findings = check_parity.check_workflow_semantics(data)

        overrides = [
            item for item in findings if item.category == "workflow-preset-overridden"
        ]
        self.assertEqual(len(overrides), 1)
        self.assertIn("windows-shipping", overrides[0].message)

    def test_equals_target_form_cannot_disguise_single_target_build(self) -> None:
        mutated = LIVE_WORKFLOW.replace(
            "cmake --build --preset windows-shipping --config MinSizeRel --parallel 1",
            "cmake --build --preset windows-shipping --config MinSizeRel --target=SparkEngine --parallel 1",
            1,
        )
        record = self.assert_weakening_is_visible(mutated, "equals-form single-target build")
        shipping_builds = [
            entry
            for entry in record["buildInvocations"]
            if entry.get("job") == "build-windows-shipping"
            and entry.get("preset") == "windows-shipping"
            # The BLD-100 ISA step is a separate, deliberate single-target build.
            and entry.get("targets") != ["CpuFloor_IsaBaseline"]
        ]
        self.assertEqual(len(shipping_builds), 1)
        self.assertEqual(shipping_builds[0]["targets"], ["SparkEngine"])
        self.assertFalse(shipping_builds[0]["buildsAllTargets"])

        data = copy.deepcopy(inventory.build_inventory())
        data["workflow"] = record
        categories = finding_categories(check_parity.check_workflow_semantics(data))
        self.assertIn("workflow-products-not-built", categories)

    def test_default_build_records_all_targets_explicitly(self) -> None:
        record = workflow_record(
            workflow_document(
                """
                lane:
                  steps:
                  - name: Build
                    run: cmake --build build --config Release --parallel
                """
            )
        )
        build = record["buildInvocations"][0]
        self.assertEqual(build["targets"], ["all"])
        self.assertTrue(build["buildsAllTargets"])

    def test_skipped_advisory_build_cannot_satisfy_a_profile(self) -> None:
        data = copy.deepcopy(inventory.build_inventory())
        data["profile"]["buildConfigurations"] = [
            entry
            for entry in data["profile"]["buildConfigurations"]
            if entry["id"] == "windows-shipping"
        ]
        data["profile"]["buildProducts"] = [
            entry
            for entry in data["profile"]["buildProducts"]
            if entry["buildProfile"] == "windows-shipping"
        ]
        data["workflow"] = inventory.workflow_tool.build_workflow_record(
            """name: probe
on: push
jobs:
  ship:
    runs-on: windows-latest
    steps:
      - name: Configure
        run: cmake --preset windows-shipping
      - name: Never build
        if: false
        continue-on-error: true
        run: cmake --build build/windows-shipping --config MinSizeRel
""",
            "probe.yml",
        )
        categories = finding_categories(check_parity.check_workflow_semantics(data))
        self.assertIn("workflow-configuration-not-built", categories)

    def test_build_matrix_producer_same_job_oidc_permission_is_blocking(self) -> None:
        needle = (
            "  build-windows-shipping:\n"
            "    name: \"Windows Shipping build matrix\"\n"
            "    runs-on: windows-2022\n"
            "    timeout-minutes: 240\n"
            "    permissions:\n"
            "      contents: read\n"
        )
        replacement = needle + "      id-token: write\n"
        self.assertIn(needle, LIVE_WORKFLOW)
        mutated = LIVE_WORKFLOW.replace(needle, replacement, 1)
        record = self.assert_weakening_is_visible(mutated, "build-matrix same-job OIDC permission added")
        data = copy.deepcopy(inventory.build_inventory())
        data["workflow"] = record
        categories = finding_categories(check_parity.check_build_matrix_producer_chain(data))
        self.assertIn("build-matrix-producer-same-job-oidc-forbidden", categories)

    def test_build_matrix_configured_producer_uses_pending_authority_validator(self) -> None:
        record = workflow_record(LIVE_WORKFLOW)
        producer_invocations = [
            item
            for item in record["buildMatrixInvocations"]
            if item["job"] == inventory._BUILD_MATRIX_PRODUCER_JOB
        ]
        parity = [item for item in producer_invocations if item["kind"] == "parity"]
        pending = [item for item in producer_invocations if item["kind"] == "pending-authority"]

        self.assertEqual(len(parity), 1)
        self.assertEqual(parity[0]["inventory"], "build-matrix-inventory.json")
        self.assertEqual(parity[0]["baseline"], "")
        self.assertEqual(len(pending), 1)
        self.assertEqual(pending[0]["inventory"], "build-matrix-inventory.json")
        self.assertEqual(pending[0]["report"], "build-matrix-parity-findings.json")
        self.assertEqual(pending[0]["output"], "build-matrix-pending-receipt.json")

        data = copy.deepcopy(inventory.build_inventory())
        data["workflow"] = record
        categories = finding_categories(check_parity.check_build_matrix_producer_chain(data))
        self.assertNotIn("build-matrix-producer-validator-disconnected", categories)

    def test_build_matrix_missing_pending_authority_validator_is_blocking(self) -> None:
        command = (
            "        python Tools/buildmatrix/validate_pending_authority.py \\\n"
            "          --inventory build-matrix-inventory.json \\\n"
            "          --report build-matrix-parity-findings.json \\\n"
            "          --output build-matrix-pending-receipt.json \\\n"
            "          > build-matrix-pending-receipt-stdout.json\n"
        )
        self.assertIn(command, LIVE_WORKFLOW)
        mutated = LIVE_WORKFLOW.replace(command, "", 1)
        record = self.assert_weakening_is_visible(mutated, "pending-authority validator removed")
        data = copy.deepcopy(inventory.build_inventory())
        data["workflow"] = record
        categories = finding_categories(check_parity.check_build_matrix_producer_chain(data))
        self.assertIn("build-matrix-producer-validator-disconnected", categories)

    def test_unresolved_matrix_cannot_satisfy_a_profile(self) -> None:
        data = copy.deepcopy(inventory.build_inventory())
        data["profile"]["buildConfigurations"] = [
            entry
            for entry in data["profile"]["buildConfigurations"]
            if entry["id"] == "windows-shipping"
        ]
        data["profile"]["buildProducts"] = [
            entry
            for entry in data["profile"]["buildProducts"]
            if entry["buildProfile"] == "windows-shipping"
        ]
        data["workflow"] = inventory.workflow_tool.build_workflow_record(
            """name: probe
on:
  push:
    branches: [Working]
jobs:
  ship:
    runs-on: windows-latest
    strategy:
      matrix: ${{ fromJSON(needs.plan.outputs.matrix) }}
    steps:
      - name: Configure
        run: cmake --preset windows-shipping
      - name: Build
        run: cmake --build build/windows-shipping --config MinSizeRel
""",
            "probe.yml",
        )
        categories = finding_categories(check_parity.check_workflow_semantics(data))
        self.assertIn("workflow-matrix-unresolved", categories)
        self.assertIn("workflow-configuration-not-built", categories)

    def test_empty_matrix_axis_cannot_satisfy_a_profile(self) -> None:
        data = copy.deepcopy(inventory.build_inventory())
        data["profile"]["buildConfigurations"] = [
            entry
            for entry in data["profile"]["buildConfigurations"]
            if entry["id"] == "windows-shipping"
        ]
        data["profile"]["buildProducts"] = [
            entry
            for entry in data["profile"]["buildProducts"]
            if entry["buildProfile"] == "windows-shipping"
        ]
        data["workflow"] = inventory.workflow_tool.build_workflow_record(
            """name: probe
on:
  push:
    branches: [Working]
jobs:
  ship:
    runs-on: windows-latest
    strategy:
      matrix:
        config: []
    steps:
      - name: Configure
        run: cmake --preset windows-shipping
      - name: Build
        run: cmake --build build/windows-shipping --config MinSizeRel
""",
            "probe.yml",
        )

        job = data["workflow"]["jobs"][0]
        self.assertFalse(job["matrixResolved"])
        categories = finding_categories(check_parity.check_workflow_semantics(data))
        self.assertIn("workflow-matrix-unresolved", categories)
        self.assertIn("workflow-configuration-not-built", categories)

    def test_manual_only_workflow_cannot_be_a_required_gate(self) -> None:
        data = copy.deepcopy(inventory.build_inventory())
        data["workflow"] = inventory.workflow_tool.build_workflow_record(
            """name: probe
on: workflow_dispatch
jobs:
  ship:
    runs-on: windows-latest
    steps:
      - name: Configure
        run: cmake --preset windows-shipping
      - name: Build
        run: cmake --build build/windows-shipping --config MinSizeRel
""",
            "probe.yml",
        )
        categories = finding_categories(check_parity.check_workflow_semantics(data))
        self.assertIn("workflow-working-branch-unreachable", categories)

    def test_closed_only_pull_request_trigger_cannot_be_a_required_gate(self) -> None:
        data = copy.deepcopy(inventory.build_inventory())
        data["workflow"] = inventory.workflow_tool.build_workflow_record(
            """name: probe
on:
  pull_request:
    branches: [Working]
    types: [closed]
jobs:
  ship:
    runs-on: windows-latest
    steps:
      - name: Configure
        run: cmake --preset windows-shipping
      - name: Build
        run: cmake --build build/windows-shipping --config MinSizeRel
""",
            "probe.yml",
        )
        categories = finding_categories(check_parity.check_workflow_semantics(data))
        self.assertIn("workflow-working-branch-unreachable", categories)


class ShellFormTests(unittest.TestCase):
    """Supported shell forms must be parsed, and confused forms must not pass."""

    def test_powershell_backtick_continuation_is_joined(self) -> None:
        script = (
            "cmake -B build " + BACKTICK + "\n  -S . " + BACKTICK + "\n  -DENABLE_EDITOR=OFF -DBUILD_TESTS=OFF"
        )
        joined = inventory.workflow_tool.logical_shell_lines(script, "pwsh")
        self.assertEqual(len(joined), 1)
        commands, unresolved = inventory.workflow_tool.parse_commands(
            script, "pwsh", {}, {}, {"job": "win", "step": "Configure"}
        )
        self.assertEqual(unresolved, [])
        self.assertEqual(commands[0]["options"], {"ENABLE_EDITOR": "OFF", "BUILD_TESTS": "OFF"})

    def test_bash_continuation_is_joined(self) -> None:
        script = "cmake -B build " + BS + "\n  -S . " + BS + "\n  -DENABLE_EDITOR=ON"
        commands, _ = inventory.workflow_tool.parse_commands(
            script, "bash", {}, {}, {"job": "nix", "step": "Configure"}
        )
        self.assertEqual(commands[0]["options"], {"ENABLE_EDITOR": "ON"})

    def test_powershell_block_parsed_as_bash_loses_arguments(self) -> None:
        # Guards the reason shell resolution matters: reading a pwsh block with
        # bash rules silently truncates the command at its first line.
        script = "cmake -B build " + BACKTICK + "\n  -S . " + BACKTICK + "\n  -DENABLE_EDITOR=OFF"
        as_pwsh = inventory.workflow_tool.logical_shell_lines(script, "pwsh")
        as_bash = inventory.workflow_tool.logical_shell_lines(script, "bash")
        self.assertEqual(len(as_pwsh), 1)
        self.assertEqual(len(as_bash), 3)

    def test_windows_runner_defaults_to_powershell(self) -> None:
        self.assertEqual(inventory.workflow_tool.effective_shell("", "", ["windows"]), "pwsh")
        self.assertEqual(inventory.workflow_tool.effective_shell("", "", ["linux"]), "bash")
        self.assertEqual(inventory.workflow_tool.effective_shell("bash", "", ["windows"]), "bash")

    def test_dangling_continuation_fails_closed(self) -> None:
        with self.assertRaises(inventory.workflow_tool.WorkflowError):
            inventory.workflow_tool.logical_shell_lines("cmake -B build " + BS, "bash")


class EnvIndirectionTests(unittest.TestCase):
    """Safe env indirection resolves; anything else is an explicit unknown."""

    def parse(self, command: str, env: dict[str, Any], shell: str = "bash"):
        return inventory.workflow_tool.parse_commands(
            command, shell, env, {}, {"job": "j", "step": "s"}
        )

    def test_workflow_env_command_word_is_resolved(self) -> None:
        commands, unresolved = self.parse("$CMAKE_CMD -B build -S . -DBUILD_TESTS=ON", {"CMAKE_CMD": "cmake"})
        self.assertEqual(unresolved, [])
        self.assertEqual(commands[0]["kind"], "configure")
        self.assertEqual(commands[0]["commandProvenance"], "env")

    def test_powershell_env_command_word_is_resolved(self) -> None:
        commands, unresolved = self.parse(
            "& $env:CMAKE -B build -S . -DBUILD_TESTS=ON", {"CMAKE": "cmake"}, "pwsh"
        )
        self.assertEqual(unresolved, [])
        self.assertEqual(commands[0]["kind"], "configure")

    def test_github_env_expression_argument_is_resolved(self) -> None:
        commands, unresolved = self.parse('cmake -S . -B "${{ env.build }}" -G Ninja', {"build": "out/dir"})
        self.assertEqual(unresolved, [])
        self.assertEqual(commands[0]["buildDir"], "out/dir")

    def test_unresolvable_command_word_is_reported_not_dropped(self) -> None:
        commands, unresolved = self.parse("$CMAKE_CMD -B build -S . -DBUILD_TESTS=ON", {})
        self.assertEqual(commands, [])
        self.assertEqual(len(unresolved), 1)
        self.assertIn("cannot resolve", unresolved[0]["reason"])

    def test_unresolvable_invocation_is_blocking(self) -> None:
        data = copy.deepcopy(inventory.build_inventory())
        data["workflow"]["unresolvedInvocations"] = [
            {"job": "j", "step": "s", "reason": "command word is a variable", "command": "$X -B b -S ."}
        ]
        findings = check_parity.check_workflow_semantics(data)
        matching = [item for item in findings if item.category == "workflow-unresolved-invocation"]
        self.assertEqual(len(matching), 1)
        self.assertEqual(matching[0].severity, "error")

    def test_disguised_cmake_invocation_still_fails_closed(self) -> None:
        with self.assertRaisesRegex(inventory.InventoryError, "unparsed"):
            inventory.extract_workflow_cmake_configs_text(
                workflow_document(
                    """
                    bad:
                      steps:
                      - name: Hidden
                        run: echo cmake -B build -S .
                    """
                )
            )


def write_codemodel_reply(
    root: Path,
    *,
    source_dir: str,
    build_dir: str,
    generator: str = "Visual Studio 17 2022",
    architecture: str = "x64",
    toolset: str | None = None,
    configuration: str = "MinSizeRel",
    targets: tuple[tuple[str, str], ...] = (("SparkEngine", "EXECUTABLE"),),
    cache: dict[str, str] | None = None,
) -> Path:
    """Write a real CMake File API reply tree, not a hand-built dict."""
    if toolset is None:
        toolset = "v143,host=x64,version=14.44.35207" if configuration == "MinSizeRel" else "v143"
    reply = root / ".cmake" / "api" / "v1" / "reply"
    reply.mkdir(parents=True, exist_ok=True)
    cmake_producer = root / "cmake-producer.exe"
    cmake_producer.write_bytes(b"synthetic-cmake-producer")
    target_refs = []
    for index, (name, kind) in enumerate(targets):
        target_file = f"target-{index}.json"
        target_id = f"{name}::@synthetic-{index}"
        suffix = {
            "EXECUTABLE": ".exe",
            "STATIC_LIBRARY": ".lib",
            "SHARED_LIBRARY": ".dll",
            "MODULE_LIBRARY": ".dll",
        }.get(kind, "")
        name_on_disk = f"{name}{suffix}"
        target_document: dict[str, Any] = {"name": name, "id": target_id, "type": kind}
        if suffix:
            target_document.update(
                {
                    "nameOnDisk": name_on_disk,
                    "artifacts": [{"path": f"bin/{configuration}/{name_on_disk}"}],
                }
            )
        write_json(reply / target_file, target_document)
        target_refs.append({"name": name, "id": target_id, "jsonFile": target_file})
    write_json(
        reply / "codemodel-v2.json",
        {
            "paths": {"source": source_dir, "build": build_dir},
            "configurations": [{"name": configuration, "targets": target_refs}],
        },
    )
    entries = {
        "CMAKE_GENERATOR": generator,
        "CMAKE_GENERATOR_PLATFORM": architecture,
        "CMAKE_GENERATOR_TOOLSET": toolset,
        "CMAKE_HOME_DIRECTORY": source_dir,
        "CMAKE_GENERATOR_INSTANCE": "C:/Program Files/Microsoft Visual Studio/2022/Community",
        "CMAKE_AR": (
            "C:/Program Files/Microsoft Visual Studio/2022/Community/"
            "VC/Tools/MSVC/14.44.35207/bin/Hostx64/x64/lib.exe"
        ),
        "CMAKE_LINKER": (
            "C:/Program Files/Microsoft Visual Studio/2022/Community/"
            "VC/Tools/MSVC/14.44.35207/bin/Hostx64/x64/link.exe"
        ),
        "SPARK_TOOLCHAIN_CXX_COMPILER": MSVC_CXX_COMPILER_PATH,
        "SPARK_TOOLCHAIN_CXX_COMPILER_ID": "MSVC",
        "SPARK_TOOLCHAIN_CXX_COMPILER_VERSION": "19.44.35230.0" if configuration == "MinSizeRel" else "19.44.35228.0",
        "SPARK_TOOLCHAIN_CXX_ARCHITECTURE": "x64",
        "SPARK_TOOLCHAIN_WINDOWS_SDK_VERSION": "10.0.26100.0",
    }
    entries.update(cache or {})
    write_json(
        reply / "cache-v2.json",
        {"entries": [{"name": name, "value": value} for name, value in sorted(entries.items())]},
    )
    write_json(
        reply / "index-0001.json",
        {
            "cmake": {
                "version": {"string": "9.9.9"},
                "paths": {"cmake": cmake_producer.as_posix()},
                "generator": {
                    "name": generator,
                    "platform": architecture,
                    "multiConfig": True,
                },
            },
            "objects": [
                {"kind": "codemodel", "version": {"major": 2}, "jsonFile": "codemodel-v2.json"},
                {"kind": "cache", "version": {"major": 2}, "jsonFile": "cache-v2.json"},
            ],
            "reply": {},
        },
    )
    return root


def write_synthetic_transaction_provenance(
    root: Path,
    profile: str,
    *,
    repository_root: str,
    commit: str = "0" * 40,
) -> None:
    """Complete a synthetic fixture with the v4 client mirror and transaction record."""
    run_id = "1" * 32
    client_name = inventory._CAPTURE_CLIENT_PREFIX + run_id
    query = inventory._capture_query(profile, run_id)
    reply = root / ".cmake" / "api" / "v1" / "reply"
    index_path = reply / "index-0001.json"
    index = json.loads(index_path.read_text(encoding="utf-8"))
    objects = {item["kind"]: item for item in index["objects"]}
    index["reply"] = {
        client_name: {
            "query.json": {
                "client": query["client"],
                "requests": query["requests"],
                "responses": [objects[request["kind"]] for request in query["requests"]],
            }
        }
    }
    write_json(index_path, index)
    evidence, snapshot, records = inventory._extract_reply_core(
        root, profile, client_name=client_name, query=query
    )
    snapshot.close()
    repository = {
        "root": repository_root,
        "commit": commit,
        "clean": True,
        "untrackedPolicy": "all-nonignored",
        "statusSha256": hashlib.sha256(b"").hexdigest(),
    }
    executable = evidence["cmakeProducer"]["executable"]
    configuration = evidence["configurations"][0]
    preset = "windows-release" if profile == "windows-validation" else profile
    record = {
        "schemaVersion": inventory._PROVENANCE_SCHEMA,
        "producer": inventory._PROVENANCE_PRODUCER,
        "profile": profile,
        "evidenceDirectory": evidence["evidenceDirectory"],
        "transaction": {
            "runId": run_id,
            "queryClient": client_name,
            "querySha256": hashlib.sha256(
                (json.dumps(query, separators=(",", ":"), sort_keys=True) + "\n").encode("utf-8")
            ).hexdigest(),
            "query": query,
            "profile": profile,
            "preset": preset,
            "configuration": configuration,
            "sourceDirectory": evidence["sourceDirectory"],
            "buildDirectory": evidence["buildDirectory"],
            "configure": {
                "executable": executable,
                "executableIdentity": inventory._executable_identity(Path(executable)),
                "version": evidence["cmakeProducer"]["version"],
                "argv": [executable, "--fresh", "--preset", preset],
                "cwd": repository_root,
                "exitCode": 0,
            },
            "repositoryBefore": repository,
            "repositoryAfter": copy.deepcopy(repository),
        },
        "ci": synthetic_ci_context(commit),
        "observed": {
            "sourceDirectory": evidence["sourceDirectory"],
            "buildDirectory": evidence["buildDirectory"],
            "preset": preset,
            "configuration": configuration,
            "generator": evidence["generator"],
            "architecture": evidence["architecture"],
            "toolset": evidence["toolset"],
            "cacheVariables": evidence["cacheVariables"],
            "cmakeProducer": evidence["cmakeProducer"],
        },
        "artifacts": {"state": "declared-not-built", "build": None, "targets": []},
        "reply": {
            "index": evidence["replyIndex"],
            "files": records,
            "digest": inventory._reply_records_digest(records),
        },
    }
    provenance_path = inventory._provenance_path(root, profile)
    provenance_path.parent.mkdir(parents=True, exist_ok=True)
    write_json(provenance_path, record)


class CodemodelProvenanceTests(unittest.TestCase):
    """Configured evidence must be bound to the tree and configuration it claims."""

    @classmethod
    def setUpClass(cls) -> None:
        cls.data = inventory.build_inventory()
        preset = inventory.resolve_configure_preset(cls.data["cmakePresets"], "windows-shipping")
        cls.shipping_cache = {
            name: str(value) for name, value in preset["cacheVariables"].items()
        }

    def bound_data(self, evidence: dict[str, Any], *, commit: str = "", clean: bool = True) -> dict[str, Any]:
        data = copy.deepcopy(self.data)
        data["repository"] = {
            "root": Path(REPO_ROOT).as_posix(),
            "commit": commit or "0" * 40,
            "clean": clean,
        }
        config = next(
            item for item in data["profile"]["buildConfigurations"]
            if item["id"] == evidence["profile"]
        )
        if config.get("preset") and evidence.get("evidenceDirectory"):
            preset = next(
                item for item in data["cmakePresets"]["configurePresets"]
                if item["name"] == config["preset"]
            )
            preset["binaryDir"] = evidence["evidenceDirectory"]
        data["configuredTargetEvidence"] = [
            evidence if item["profile"] == evidence["profile"] else item
            for item in data["configuredTargetEvidence"]
        ]
        return data

    def shipping_evidence(self, directory: Path, **kwargs: Any) -> dict[str, Any]:
        capture = bool(kwargs.pop("capture", True))
        defaults: dict[str, Any] = {
            "source_dir": Path(REPO_ROOT).as_posix(),
            "build_dir": directory.as_posix(),
            "cache": self.shipping_cache,
        }
        defaults.update(kwargs)
        write_codemodel_reply(directory, **defaults)
        if capture:
            write_synthetic_transaction_provenance(
                directory,
                "windows-shipping",
                repository_root=Path(REPO_ROOT).as_posix(),
            )
        with (
            synthetic_capture_contract(directory),
            mock.patch.dict(os.environ, synthetic_ci_environment(), clear=False),
        ):
            return inventory.extract_codemodel_targets(directory, "windows-shipping", "0" * 40)

    def test_root_cmake_exports_actual_msvc_toolchain_metadata(self) -> None:
        cmake = (Path(REPO_ROOT) / "CMakeLists.txt").read_text(encoding="utf-8")
        for name in MSVC_TOOLCHAIN_PROVENANCE_CACHE_NAMES:
            self.assertIn(f"set({name}", cmake)

    def test_msvc_compiler_provenance_is_required(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            evidence = self.shipping_evidence(Path(raw))

        for name in MSVC_TOOLCHAIN_PROVENANCE_CACHE_NAMES:
            evidence["cacheVariables"].pop(name, None)
        categories = self.categories(self.bound_data(evidence))
        self.assertIn("codemodel-toolchain-incomplete", categories)

    def test_valid_absolute_msvc_compiler_path_is_accepted(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            evidence = self.shipping_evidence(Path(raw))

        categories = self.categories(self.bound_data(evidence))
        self.assertNotIn("codemodel-toolchain-mismatch", categories)
        self.assertNotIn("codemodel-shipping-toolchain-mismatch", categories)

    def test_shipping_rejects_exact_compiler_sdk_and_toolset_patch_drift(self) -> None:
        for changes in (
            {"SPARK_TOOLCHAIN_CXX_COMPILER_VERSION": "19.44.35228.0"},
            {"SPARK_TOOLCHAIN_WINDOWS_SDK_VERSION": "10.0.22621.0"},
            {"SPARK_TOOLCHAIN_CXX_COMPILER": MSVC_CXX_COMPILER_PATH.replace("35207", "35208"),
             "CMAKE_AR": MSVC_CXX_COMPILER_PATH.replace("35207", "35208").replace("cl.exe", "lib.exe"),
             "CMAKE_LINKER": MSVC_CXX_COMPILER_PATH.replace("35207", "35208").replace("cl.exe", "link.exe")},
        ):
            with self.subTest(changes=changes), tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
                evidence = self.shipping_evidence(Path(raw), cache=dict(self.shipping_cache, **changes))
                self.assertIn("codemodel-shipping-toolchain-mismatch", self.categories(self.bound_data(evidence)))

    def test_shipping_policy_is_loaded_from_trusted_checker_checkout(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            evidence = self.shipping_evidence(Path(raw))
        data = self.bound_data(evidence)
        data["repository"]["root"] = "Z:/untrusted-producer"
        with mock.patch.object(check_parity, "load_policy", wraps=check_parity.load_policy) as load:
            self.categories(data)
        load.assert_called_once_with(REPO_ROOT)

    def test_missing_or_malformed_shipping_policy_is_blocking(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            evidence = self.shipping_evidence(Path(raw))
        with mock.patch.object(check_parity, "load_policy", side_effect=check_parity.ShippingToolchainError("bad policy")):
            self.assertIn("codemodel-shipping-toolchain-mismatch", self.categories(self.bound_data(evidence)))

    def test_validation_release_keeps_local_compiler_patch_without_shipping_policy(self) -> None:
        preset = inventory.resolve_configure_preset(self.data["cmakePresets"], "windows-release")
        cache = {name: str(value) for name, value in preset["cacheVariables"].items()}
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            directory = Path(raw)
            write_codemodel_reply(directory, source_dir=REPO_ROOT.as_posix(), build_dir=directory.as_posix(),
                                  configuration="Release", cache=cache)
            write_synthetic_transaction_provenance(directory, "windows-validation", repository_root=REPO_ROOT.as_posix())
            with synthetic_capture_contract(directory, "windows-validation"), mock.patch.dict(os.environ, synthetic_ci_environment(), clear=False):
                evidence = inventory.extract_codemodel_targets(directory, "windows-validation", "0" * 40)
        self.assertEqual(evidence["cacheVariables"]["SPARK_TOOLCHAIN_CXX_COMPILER_VERSION"], "19.44.35228.0")
        with mock.patch.object(check_parity, "load_policy", side_effect=AssertionError("Release must not load Shipping policy")):
            categories = self.categories(self.bound_data(evidence))
        self.assertNotIn("codemodel-toolchain-mismatch", categories)
        self.assertNotIn("codemodel-shipping-toolchain-mismatch", categories)

    def test_msvc_compiler_path_must_agree_with_linker_toolset(self) -> None:
        cache = dict(self.shipping_cache)
        cache["SPARK_TOOLCHAIN_CXX_COMPILER"] = MSVC_CXX_COMPILER_PATH.replace(
            "14.44.35207", "14.43.35207"
        )
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            evidence = self.shipping_evidence(Path(raw), cache=cache)

        categories = self.categories(self.bound_data(evidence))
        self.assertIn("codemodel-toolchain-mismatch", categories)

    def test_msvc_compiler_metadata_must_identify_msvc(self) -> None:
        cache = dict(self.shipping_cache)
        cache["SPARK_TOOLCHAIN_CXX_COMPILER_ID"] = "GNU"
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            evidence = self.shipping_evidence(Path(raw), cache=cache)

        categories = self.categories(self.bound_data(evidence))
        self.assertIn("codemodel-toolchain-mismatch", categories)

    def categories(self, data: dict[str, Any]) -> set[str]:
        return {item.category for item in check_parity.check_codemodel_provenance(data)}

    def test_real_reply_tree_is_parsed_end_to_end(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            evidence = self.shipping_evidence(Path(raw))
        self.assertEqual(evidence["status"], "available")
        self.assertEqual(evidence["generator"], "Visual Studio 17 2022")
        self.assertEqual(evidence["toolset"], "v143,host=x64,version=14.44.35207")
        self.assertEqual(evidence["configurations"], ["MinSizeRel"])
        self.assertEqual(evidence["producerProvenance"]["state"], "unavailable")
        self.assertEqual(
            evidence["producerProvenance"]["authority"],
            inventory._BUILD_MATRIX_EXTERNAL_AUTHORITY,
        )
        self.assertEqual(evidence["producerProvenance"]["structuralState"], "validated")
        self.assertEqual(evidence["targets"], [
            {
                "target": "SparkEngine",
                "id": "SparkEngine::@synthetic-0",
                "kind": "executable",
                "configuration": "MinSizeRel",
                "artifactState": "declared-not-built",
                "nameOnDisk": "SparkEngine.exe",
                "artifacts": [(Path(evidence["buildDirectory"]) / "bin/MinSizeRel/SparkEngine.exe").as_posix()],
            }
        ])
        self.assertNotIn("codemodel-source-mismatch", self.categories(self.bound_data(evidence)))
        self.assertIn(
            "codemodel-producer-authority-unavailable",
            self.categories(self.bound_data(evidence)),
        )

    def test_structural_shipping_evidence_replaces_absence_without_authority(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            evidence = self.shipping_evidence(Path(raw))
        report = check_parity.build_report(self.bound_data(evidence))
        self.assertEqual(evidence["status"], "available")
        self.assertFalse(
            any(
                item["category"] == "configured-evidence-absent"
                and "windows-shipping" in item["message"]
                for item in report["findings"]
            )
        )
        authority_finding = next(
            item
            for item in report["findings"]
            if item["category"] == "codemodel-producer-authority-unavailable"
        )
        self.assertEqual(authority_finding["severity"], "error")
        self.assertEqual(report["state"], "blocked")

    def test_capture_owns_query_configure_and_new_matching_index(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            # The real capture resolves the executable. Match the actual casing
            # of a Windows TEMP path when writing the synthetic producer record.
            trust_root = Path(raw).resolve(strict=True)
            source = trust_root / "source"
            build = source / "build" / "windows-shipping"
            source.mkdir()
            executable = trust_root / "cmake.exe"
            executable.write_bytes(b"synthetic-cmake")
            repository = {
                "root": source.as_posix(),
                "commit": "0" * 40,
                "clean": True,
                "untrackedPolicy": "all-nonignored",
                "statusSha256": hashlib.sha256(b"").hexdigest(),
            }
            config = {
                "id": "windows-shipping",
                "preset": "windows-shipping",
                "configuration": "MinSizeRel",
            }
            configure_calls: list[list[str]] = []
            build_calls: list[list[str]] = []

            def fake_run(arguments: list[str], **kwargs: Any) -> subprocess.CompletedProcess[str]:
                if arguments[1:] == ["--version"]:
                    return subprocess.CompletedProcess(arguments, 0, "cmake version 9.9.9\n", "")
                if arguments[1:2] == ["--build"]:
                    build_calls.append(list(arguments))
                    artifact = build / "bin" / "MinSizeRel" / "SparkEngine.exe"
                    artifact.parent.mkdir(parents=True, exist_ok=True)
                    artifact.write_bytes(b"built-spark-engine")
                    return subprocess.CompletedProcess(arguments, 0, "", "")
                configure_calls.append(list(arguments))
                write_codemodel_reply(
                    build,
                    source_dir=source.as_posix(),
                    build_dir=build.as_posix(),
                    cache=self.shipping_cache,
                    targets=(("SparkEngine", "EXECUTABLE"), ("maintenance", "UTILITY")),
                )
                query_path = next(
                    (build / ".cmake" / "api" / "v1" / "query").glob("client-*/query.json")
                )
                query = json.loads(query_path.read_text(encoding="utf-8"))
                client_name = query_path.parent.name
                index_path = build / ".cmake" / "api" / "v1" / "reply" / "index-0001.json"
                index = json.loads(index_path.read_text(encoding="utf-8"))
                index["cmake"]["paths"]["cmake"] = executable.as_posix()
                objects = {item["kind"]: item for item in index["objects"]}
                index["reply"] = {
                    client_name: {
                        "query.json": {
                            "client": query["client"],
                            "requests": query["requests"],
                            "responses": [objects[item["kind"]] for item in query["requests"]],
                        }
                    }
                }
                write_json(index_path, index)
                return subprocess.CompletedProcess(arguments, 0, "", "")

            with (
                mock.patch.object(inventory, "REPO_ROOT", source),
                mock.patch.object(
                    inventory,
                    "_capture_plan",
                    return_value=(
                        config,
                        source,
                        build,
                        [executable.as_posix(), "--fresh", "--preset", "windows-shipping"],
                    ),
                ),
                mock.patch.object(inventory, "_repository_provenance", return_value=repository),
                mock.patch.object(inventory, "_capture_material_errors", return_value=[]),
                mock.patch.object(inventory.subprocess, "run", side_effect=fake_run),
                mock.patch.dict(os.environ, synthetic_ci_environment(), clear=False),
            ):
                record_path = inventory.capture_codemodel_transaction(
                    build, "windows-shipping", cmake_executable=executable, build=True
                )
                evidence = inventory.extract_codemodel_targets(build, "windows-shipping")

            self.assertTrue(record_path.is_file())
            self.assertEqual(
                configure_calls,
                [[executable.as_posix(), "--fresh", "--preset", "windows-shipping"]],
            )
            self.assertEqual(
                build_calls,
                [[
                    executable.as_posix(), "--build", build.as_posix(), "--config", "MinSizeRel", "--parallel"
                ]],
            )
            self.assertEqual(evidence["status"], "available")
            self.assertEqual(evidence["producerProvenance"]["state"], "unavailable")
            self.assertEqual(
                evidence["producerProvenance"]["artifactState"],
                "locally-observed-post-build",
            )
            targets = {target["target"]: target for target in evidence["targets"]}
            self.assertEqual(targets["SparkEngine"]["artifactState"], "locally-observed-post-build")
            self.assertEqual(targets["maintenance"]["artifactState"], "locally-observed-post-build")
            self.assertEqual(targets["maintenance"]["artifacts"], [])
            self.assertEqual(targets["maintenance"]["artifactIdentities"], [])
            self.assertFalse(
                any((build / ".cmake" / "api" / "v1" / "query").glob("client-*"))
            )

    def test_capture_omits_absent_optional_pdb_after_hashing_linked_product(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            build = Path(raw)
            product = build / "bin" / "SparkEngine.dll"
            pdb = build / "bin" / "SparkEngine.pdb"
            product.parent.mkdir()
            product.write_bytes(b"linked-product")
            evidence = {
                "targets": [{
                    "id": "SparkEngine::@synthetic",
                    "target": "SparkEngine",
                    "configuration": "MinSizeRel",
                    "kind": "shared_library",
                    "nameOnDisk": product.name,
                    "artifacts": [product.as_posix(), pdb.as_posix()],
                }]
            }

            manifest = inventory._capture_artifact_manifest(evidence, build)

            self.assertEqual(evidence["targets"][0]["artifacts"], [product.as_posix(), pdb.as_posix()])
            self.assertEqual(
                manifest[0]["artifactIdentities"],
                [{
                    "path": inventory._normalize_directory(str(product)),
                    "bytes": len(b"linked-product"),
                    "sha256": hashlib.sha256(b"linked-product").hexdigest(),
                }],
            )

            inventory._apply_verified_artifact_manifest(evidence, manifest)

            self.assertEqual(
                evidence["targets"][0]["artifacts"],
                [inventory._normalize_directory(str(product))],
            )
            self.assertEqual(
                evidence["targets"][0]["artifactIdentities"],
                manifest[0]["artifactIdentities"],
            )
            self.assertEqual(
                evidence["targets"][0]["artifactState"],
                "locally-observed-post-build",
            )

    def test_capture_rejects_missing_non_pdb_artifact(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            build = Path(raw)
            missing = build / "bin" / "SparkEngine.dll"
            evidence = {
                "targets": [{
                    "id": "SparkEngine::@synthetic",
                    "target": "SparkEngine",
                    "configuration": "MinSizeRel",
                    "kind": "shared_library",
                    "nameOnDisk": missing.name,
                    "artifacts": [missing.as_posix()],
                }]
            }

            with self.assertRaises(inventory.InventoryError):
                inventory._capture_artifact_manifest(evidence, build)

    def test_verified_manifest_rejects_duplicate_artifact_identity_paths(self) -> None:
        evidence = {
            "targets": [{
                "id": "SparkEngine::@synthetic",
                "target": "SparkEngine",
                "configuration": "MinSizeRel",
                "artifacts": ["C:/build/SparkEngine.exe", "C:/build/SparkEngine.pdb"],
            }]
        }
        duplicate = {"path": "C:/build/SparkEngine.exe", "bytes": 1, "sha256": "a" * 64}
        manifest = [{
            "id": "SparkEngine::@synthetic",
            "target": "SparkEngine",
            "configuration": "MinSizeRel",
            "artifactIdentities": [duplicate, copy.deepcopy(duplicate)],
        }]

        with self.assertRaisesRegex(inventory.InventoryError, "repeats an artifact"):
            inventory._apply_verified_artifact_manifest(evidence, manifest)

    def test_verified_manifest_rejects_cross_target_artifact_alias(self) -> None:
        for second_path in ("C:/build/shared.exe", "c:\\BUILD\\SHARED.EXE"):
            with self.subTest(second_path=second_path):
                evidence = {
                    "targets": [
                        {"id": "First::@synthetic", "target": "First", "configuration": "MinSizeRel"},
                        {"id": "Second::@synthetic", "target": "Second", "configuration": "MinSizeRel"},
                    ]
                }
                manifest = [
                    {
                        "id": "First::@synthetic",
                        "target": "First",
                        "configuration": "MinSizeRel",
                        "artifactIdentities": [{
                            "path": "C:/build/shared.exe", "bytes": 1, "sha256": "a" * 64,
                        }],
                    },
                    {
                        "id": "Second::@synthetic",
                        "target": "Second",
                        "configuration": "MinSizeRel",
                        "artifactIdentities": [{
                            "path": second_path, "bytes": 1, "sha256": "a" * 64,
                        }],
                    },
                ]

                with self.assertRaisesRegex(inventory.InventoryError, "claimed by multiple targets"):
                    inventory._apply_verified_artifact_manifest(evidence, manifest)

    def test_parity_rejects_cross_target_artifact_alias(self) -> None:
        data = copy.deepcopy(self.data)
        shipping = next(
            item
            for item in data["profile"]["buildConfigurations"]
            if item["id"] == "windows-shipping"
        )
        data["profile"]["buildConfigurations"] = [shipping]
        data["profile"]["buildProducts"] = [
            {
                "target": target,
                "kind": "executable",
                "buildProfile": "windows-shipping",
                "applicability": "required",
            }
            for target in ("First", "Second")
        ]
        shared_path = "C:/build/shared.exe"
        data["configuredTargetEvidence"] = [{
            "profile": "windows-shipping",
            "status": "available",
            "buildDirectory": "C:/build",
            "targets": [
                {
                    "target": target,
                    "id": f"{target}::@synthetic",
                    "kind": "executable",
                    "configuration": "MinSizeRel",
                    "artifactState": "declared-not-built",
                    "nameOnDisk": "shared.exe",
                    "artifacts": [shared_path],
                }
                for target in ("First", "Second")
            ],
        }]

        findings = check_parity.check_configured_targets(data)
        aliases = [item for item in findings if item.category == "configured-target-artifact-alias"]
        self.assertEqual(len(aliases), 1)

    def test_capture_matches_windows_primary_product_case_insensitively(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            build = Path(raw)
            product = build / "bin" / "SparkEngine.DLL"
            pdb = build / "bin" / "SparkEngine.pdb"
            product.parent.mkdir()
            product.write_bytes(b"linked-product")
            evidence = {
                "targets": [{
                    "id": "SparkEngine::@synthetic",
                    "target": "SparkEngine",
                    "configuration": "MinSizeRel",
                    "kind": "shared_library",
                    "nameOnDisk": "sparkengine.dll",
                    "artifacts": [product.as_posix(), pdb.as_posix()],
                }]
            }

            manifest = inventory._capture_artifact_manifest(evidence, build)

            self.assertEqual(len(manifest[0]["artifactIdentities"]), 1)

    def test_capture_rejects_missing_primary_even_when_import_library_exists(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            build = Path(raw)
            product = build / "bin" / "SparkEngine.dll"
            import_library = build / "lib" / "SparkEngine.lib"
            pdb = build / "bin" / "SparkEngine.pdb"
            import_library.parent.mkdir()
            import_library.write_bytes(b"import-library")
            evidence = {
                "targets": [{
                    "id": "SparkEngine::@synthetic",
                    "target": "SparkEngine",
                    "configuration": "MinSizeRel",
                    "kind": "shared_library",
                    "nameOnDisk": product.name,
                    "artifacts": [product.as_posix(), import_library.as_posix(), pdb.as_posix()],
                }]
            }

            with self.assertRaises(inventory.InventoryError):
                inventory._capture_artifact_manifest(evidence, build)

    def test_capture_does_not_treat_existing_invalid_pdb_as_optional(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            build = Path(raw)
            product = build / "bin" / "SparkEngine.dll"
            invalid_pdb = build / "bin" / "SparkEngine.pdb"
            product.parent.mkdir()
            product.write_bytes(b"linked-product")
            invalid_pdb.mkdir()
            evidence = {
                "targets": [{
                    "id": "SparkEngine::@synthetic",
                    "target": "SparkEngine",
                    "configuration": "MinSizeRel",
                    "kind": "shared_library",
                    "nameOnDisk": product.name,
                    "artifacts": [product.as_posix(), invalid_pdb.as_posix()],
                }]
            }

            with self.assertRaises(inventory.InventoryError):
                inventory._capture_artifact_manifest(evidence, build)

    def test_owned_query_cleanup_retries_one_transient_deletion_denial(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            client_directory = Path(raw) / "client-spark-build-matrix-test"
            client_directory.mkdir()
            query_path = client_directory / "query.json"
            query_path.write_text("{}\n", encoding="utf-8")
            original_unlink = Path.unlink
            denials = 0

            def transient_unlink(path: Path, *args: Any, **kwargs: Any) -> None:
                nonlocal denials
                if path == query_path and denials == 0:
                    denials += 1
                    raise PermissionError("simulated transient deletion denial")
                original_unlink(path, *args, **kwargs)

            with (
                mock.patch.object(
                    Path, "unlink", autospec=True, side_effect=transient_unlink
                ),
                mock.patch.object(inventory.time, "sleep") as sleep,
            ):
                failure = inventory._cleanup_owned_query_client(
                    query_path, client_directory, "windows-shipping"
                )

            self.assertIsNone(failure)
            self.assertEqual(denials, 1)
            sleep.assert_called_once_with(inventory._QUERY_CLEANUP_RETRY_DELAY_SECONDS)
            self.assertFalse(query_path.exists())
            self.assertFalse(client_directory.exists())

    def test_owned_query_cleanup_accepts_final_denial_when_owned_paths_are_gone(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            client_directory = Path(raw) / "client-spark-build-matrix-test"
            client_directory.mkdir()
            query_path = client_directory / "query.json"
            query_path.write_text("{}\n", encoding="utf-8")
            original_unlink = Path.unlink
            denials = 0

            def final_denial_after_removal(path: Path, *args: Any, **kwargs: Any) -> None:
                nonlocal denials
                if path == query_path:
                    denials += 1
                    if denials == inventory._QUERY_CLEANUP_ATTEMPTS:
                        original_unlink(path, *args, **kwargs)
                        client_directory.rmdir()
                    raise PermissionError("simulated final deletion denial")
                original_unlink(path, *args, **kwargs)

            with (
                mock.patch.object(
                    Path, "unlink", autospec=True, side_effect=final_denial_after_removal
                ),
                mock.patch.object(inventory.time, "sleep") as sleep,
            ):
                failure = inventory._cleanup_owned_query_client(
                    query_path, client_directory, "windows-shipping"
                )

            self.assertIsNone(failure)
            self.assertEqual(denials, inventory._QUERY_CLEANUP_ATTEMPTS)
            self.assertEqual(sleep.call_count, inventory._QUERY_CLEANUP_ATTEMPTS - 1)
            self.assertFalse(query_path.exists())
            self.assertFalse(client_directory.exists())

    def test_owned_query_cleanup_removes_empty_client_when_query_is_already_absent(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            client_directory = Path(raw) / "client-spark-build-matrix-test"
            client_directory.mkdir()
            query_path = client_directory / "query.json"

            failure = inventory._cleanup_owned_query_client(
                query_path, client_directory, "windows-shipping"
            )

            self.assertIsNone(failure)
            self.assertFalse(client_directory.exists())

    def test_owned_query_cleanup_does_not_retry_non_access_error(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            client_directory = Path(raw) / "client-spark-build-matrix-test"
            client_directory.mkdir()
            query_path = client_directory / "query.json"
            query_path.write_text("{}\n", encoding="utf-8")
            original_unlink = Path.unlink
            calls = 0

            def failing_unlink(path: Path, *args: Any, **kwargs: Any) -> None:
                nonlocal calls
                if path == query_path:
                    calls += 1
                    raise OSError("simulated non-access deletion failure")
                original_unlink(path, *args, **kwargs)

            try:
                with (
                    mock.patch.object(Path, "unlink", autospec=True, side_effect=failing_unlink),
                    mock.patch.object(inventory.time, "sleep") as sleep,
                ):
                    failure = inventory._cleanup_owned_query_client(
                        query_path, client_directory, "windows-shipping"
                    )
                self.assertIsInstance(failure, inventory.InventoryError)
                self.assertIn("cannot remove owned File API query file", str(failure))
                self.assertEqual(calls, 1)
                sleep.assert_not_called()
            finally:
                query_path.unlink(missing_ok=True)
                client_directory.rmdir()

    def test_owned_query_cleanup_rejects_persistent_deletion_denial(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            client_directory = Path(raw) / "client-spark-build-matrix-test"
            client_directory.mkdir()
            query_path = client_directory / "query.json"
            query_path.write_text("{}\n", encoding="utf-8")
            original_unlink = Path.unlink
            denials = 0

            def persistent_unlink(path: Path, *args: Any, **kwargs: Any) -> None:
                nonlocal denials
                if path == query_path:
                    denials += 1
                    raise PermissionError("simulated persistent deletion denial")
                original_unlink(path, *args, **kwargs)

            try:
                with (
                    mock.patch.object(
                        Path, "unlink", autospec=True, side_effect=persistent_unlink
                    ),
                    mock.patch.object(inventory.time, "sleep") as sleep,
                ):
                    failure = inventory._cleanup_owned_query_client(
                        query_path, client_directory, "windows-shipping"
                    )
                self.assertIsInstance(failure, inventory.InventoryError)
                self.assertRegex(
                    str(failure),
                    r"cannot remove owned File API query client after .* retained .*query\.json",
                )
                self.assertEqual(denials, inventory._QUERY_CLEANUP_ATTEMPTS)
                self.assertEqual(sleep.call_count, inventory._QUERY_CLEANUP_ATTEMPTS - 1)
                self.assertTrue(query_path.is_file())
                self.assertTrue(client_directory.is_dir())
            finally:
                query_path.unlink(missing_ok=True)
                client_directory.rmdir()

    def test_owned_query_cleanup_retries_one_transient_directory_deletion_denial(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            client_directory = Path(raw) / "client-spark-build-matrix-test"
            client_directory.mkdir()
            query_path = client_directory / "query.json"
            query_path.write_text("{}\n", encoding="utf-8")
            original_rmdir = Path.rmdir
            denials = 0

            def transient_rmdir(path: Path, *args: Any, **kwargs: Any) -> None:
                nonlocal denials
                if path == client_directory and denials == 0:
                    denials += 1
                    raise PermissionError("simulated transient directory deletion denial")
                original_rmdir(path, *args, **kwargs)

            with (
                mock.patch.object(Path, "rmdir", autospec=True, side_effect=transient_rmdir),
                mock.patch.object(inventory.time, "sleep") as sleep,
            ):
                failure = inventory._cleanup_owned_query_client(
                    query_path, client_directory, "windows-shipping"
                )

            self.assertIsNone(failure)
            self.assertEqual(denials, 1)
            sleep.assert_called_once_with(inventory._QUERY_CLEANUP_RETRY_DELAY_SECONDS)
            self.assertFalse(query_path.exists())
            self.assertFalse(client_directory.exists())

    def test_owned_query_cleanup_rejects_persistent_directory_deletion_denial(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            client_directory = Path(raw) / "client-spark-build-matrix-test"
            client_directory.mkdir()
            query_path = client_directory / "query.json"
            query_path.write_text("{}\n", encoding="utf-8")
            original_rmdir = Path.rmdir
            denials = 0

            def persistent_rmdir(path: Path, *args: Any, **kwargs: Any) -> None:
                nonlocal denials
                if path == client_directory:
                    denials += 1
                    raise PermissionError("simulated persistent directory deletion denial")
                original_rmdir(path, *args, **kwargs)

            try:
                with (
                    mock.patch.object(Path, "rmdir", autospec=True, side_effect=persistent_rmdir),
                    mock.patch.object(inventory.time, "sleep") as sleep,
                ):
                    failure = inventory._cleanup_owned_query_client(
                        query_path, client_directory, "windows-shipping"
                    )
                self.assertIsInstance(failure, inventory.InventoryError)
                self.assertRegex(
                    str(failure),
                    r"cannot remove owned File API query client after .* retained .*client-spark-build-matrix-test",
                )
                self.assertIn("persistent directory deletion denial", str(failure))
                self.assertEqual(denials, inventory._QUERY_CLEANUP_ATTEMPTS)
                self.assertEqual(sleep.call_count, inventory._QUERY_CLEANUP_ATTEMPTS - 1)
                self.assertFalse(query_path.exists())
                self.assertTrue(client_directory.is_dir())
            finally:
                original_rmdir(client_directory)

    def test_capture_preserves_primary_failure_when_query_cleanup_also_fails(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            trust_root = Path(raw)
            source = trust_root / "source"
            build = source / "build" / "windows-shipping"
            source.mkdir()
            build.mkdir(parents=True)
            executable = trust_root / "cmake.exe"
            repository = {
                "root": source.as_posix(),
                "commit": "0" * 40,
                "clean": True,
                "untrackedPolicy": "all-nonignored",
                "statusSha256": hashlib.sha256(b"").hexdigest(),
            }
            config = {
                "id": "windows-shipping",
                "preset": "windows-shipping",
                "configuration": "MinSizeRel",
            }
            cleanup_failure = inventory.InventoryError("simulated cleanup failure")
            with (
                mock.patch.object(inventory, "REPO_ROOT", source),
                mock.patch.object(inventory, "_resolve_cmake_executable", return_value=executable),
                mock.patch.object(
                    inventory,
                    "_capture_plan",
                    return_value=(
                        config,
                        source,
                        build,
                        [executable.as_posix(), "--fresh", "--preset", "windows-shipping"],
                    ),
                ),
                mock.patch.object(inventory, "_repository_provenance", return_value=repository),
                mock.patch.object(inventory, "_github_actions_context", return_value=synthetic_ci_context()),
                mock.patch.object(
                    inventory,
                    "_write_atomic",
                    side_effect=inventory.InventoryError("primary capture failure"),
                ),
                mock.patch.object(
                    inventory, "_cleanup_owned_query_client", return_value=cleanup_failure
                ) as cleanup,
            ):
                with self.assertRaisesRegex(inventory.InventoryError, "primary capture failure"):
                    inventory.capture_codemodel_transaction(
                        build, "windows-shipping", cmake_executable=executable
                    )
            cleanup.assert_called_once()

    def test_capture_rejects_persistent_query_cleanup_after_success(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            trust_root = Path(raw)
            source = trust_root / "source"
            build = source / "build" / "windows-shipping"
            source.mkdir()
            build.mkdir(parents=True)
            executable = trust_root / "cmake.exe"
            repository = {
                "root": source.as_posix(),
                "commit": "0" * 40,
                "clean": True,
                "untrackedPolicy": "all-nonignored",
                "statusSha256": hashlib.sha256(b"").hexdigest(),
            }
            config = {
                "id": "windows-shipping",
                "preset": "windows-shipping",
                "configuration": "MinSizeRel",
            }
            evidence = {
                "replyIndex": "index-0001.json",
                "cmakeProducer": {"executable": executable.as_posix(), "version": "9.9.9"},
                "sourceDirectory": source.as_posix(),
                "buildDirectory": build.as_posix(),
                "generator": "Ninja",
                "architecture": "",
                "toolset": "",
                "cacheVariables": {},
                "evidenceDirectory": build.as_posix(),
            }
            snapshot = mock.Mock(spec_set=("assert_stable", "close"))
            cleanup_failure = inventory.InventoryError(
                "windows-shipping: cannot remove owned File API query client after retries"
            )
            with (
                mock.patch.object(inventory, "REPO_ROOT", source),
                mock.patch.object(inventory, "_resolve_cmake_executable", return_value=executable),
                mock.patch.object(
                    inventory,
                    "_capture_plan",
                    return_value=(
                        config,
                        source,
                        build,
                        [executable.as_posix(), "--fresh", "--preset", "windows-shipping"],
                    ),
                ),
                mock.patch.object(inventory, "_repository_provenance", return_value=repository),
                mock.patch.object(inventory, "_github_actions_context", return_value=synthetic_ci_context()),
                mock.patch.object(inventory, "_executable_identity", return_value={"sha256": "a" * 64}),
                mock.patch.object(inventory, "_existing_index_identities", return_value=set()),
                mock.patch.object(inventory, "_capture_material_errors", return_value=[]),
                mock.patch.object(
                    inventory,
                    "_extract_reply_core",
                    return_value=(evidence, snapshot, {"index-0001.json": "a" * 64}),
                ),
                mock.patch.object(inventory, "_load_provenance_document"),
                mock.patch.object(
                    inventory.subprocess,
                    "run",
                    side_effect=[
                        subprocess.CompletedProcess(
                            [executable.as_posix(), "--version"],
                            0,
                            "cmake version 9.9.9\n",
                            "",
                        ),
                        subprocess.CompletedProcess(
                            [executable.as_posix(), "--fresh", "--preset", "windows-shipping"], 0, "", ""
                        ),
                    ],
                ),
                mock.patch.object(
                    inventory, "_cleanup_owned_query_client", return_value=cleanup_failure
                ) as cleanup,
            ):
                with self.assertRaisesRegex(
                    inventory.InventoryError, "cannot remove owned File API query client"
                ):
                    inventory.capture_codemodel_transaction(
                        build, "windows-shipping", cmake_executable=executable
                    )
            cleanup.assert_called_once()

    def test_capture_rejects_cmake_replacement_during_version_query(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            trust_root = Path(raw)
            source = trust_root / "source"
            build = source / "build" / "windows-shipping"
            source.mkdir()
            executable = trust_root / "cmake.exe"
            executable.write_bytes(b"first-cmake")
            repository = {
                "root": source.as_posix(),
                "commit": "0" * 40,
                "clean": True,
                "untrackedPolicy": "all-nonignored",
                "statusSha256": hashlib.sha256(b"").hexdigest(),
            }
            config = {
                "id": "windows-shipping",
                "preset": "windows-shipping",
                "configuration": "MinSizeRel",
            }

            def fake_run(arguments: list[str], **kwargs: Any) -> subprocess.CompletedProcess[str]:
                if arguments[1:] == ["--version"]:
                    executable.write_bytes(b"other-cmake")
                    return subprocess.CompletedProcess(arguments, 0, "cmake version 9.9.9\n", "")
                raise AssertionError("configure must not run after executable replacement")

            with (
                mock.patch.object(inventory, "REPO_ROOT", source),
                mock.patch.object(
                    inventory,
                    "_capture_plan",
                    return_value=(
                        config,
                        source,
                        build,
                        [executable.as_posix(), "--fresh", "--preset", "windows-shipping"],
                    ),
                ),
                mock.patch.object(inventory, "_repository_provenance", return_value=repository),
                mock.patch.object(inventory.subprocess, "run", side_effect=fake_run),
                mock.patch.dict(os.environ, synthetic_ci_environment(), clear=False),
            ):
                with self.assertRaisesRegex(inventory.InventoryError, "changed while querying"):
                    inventory.capture_codemodel_transaction(
                        build, "windows-shipping", cmake_executable=executable
                    )

    def test_reply_without_cache_object_is_refused(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            reply = Path(raw) / ".cmake" / "api" / "v1" / "reply"
            reply.mkdir(parents=True)
            write_json(reply / "codemodel-v2.json", {"paths": {}, "configurations": []})
            write_json(
                reply / "index-0001.json",
                {"objects": [{"kind": "codemodel", "version": {"major": 2}, "jsonFile": "codemodel-v2.json"}]},
            )
            evidence = inventory.extract_codemodel_targets(Path(raw), "windows-shipping")
        self.assertEqual(evidence["status"], "invalid")
        self.assertIn("cache-v2", evidence["rejection"])

    def test_foreign_source_tree_is_rejected(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            evidence = self.shipping_evidence(Path(raw), source_dir="/some/other/checkout")
        self.assertIn("codemodel-source-mismatch", self.categories(self.bound_data(evidence)))

    def test_arbitrary_build_directory_relabelled_is_rejected(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            evidence = self.shipping_evidence(
                Path(raw), build_dir="/tmp/some-other-build", capture=False
            )
        self.assertIn("codemodel-build-dir-mismatch", self.categories(self.bound_data(evidence)))

    def test_wrong_generator_is_rejected(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            evidence = self.shipping_evidence(Path(raw), generator="Ninja")
        self.assertIn("codemodel-generator-mismatch", self.categories(self.bound_data(evidence)))

    def test_msvc_toolchain_identity_is_required(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            evidence = self.shipping_evidence(Path(raw))

        for name in inventory._MSVC_TOOLCHAIN_CACHE_NAMES:
            evidence["cacheVariables"].pop(name, None)
        categories = self.categories(self.bound_data(evidence))
        self.assertIn("codemodel-toolchain-incomplete", categories)

    def test_msvc_toolchain_installations_must_agree(self) -> None:
        cache = dict(self.shipping_cache)
        cache.update(
            {
                "CMAKE_GENERATOR_INSTANCE": "C:/Program Files/Microsoft Visual Studio/2022/Community",
                "CMAKE_AR": (
                    "C:/Program Files/Microsoft Visual Studio/2022/Community/"
                    "VC/Tools/MSVC/14.44.35207/bin/Hostx64/x64/lib.exe"
                ),
                "CMAKE_LINKER": (
                    "C:/Program Files/Microsoft Visual Studio/2022/Community/"
                    "VC/Tools/MSVC/14.45.40000/bin/Hostx64/x64/link.exe"
                ),
            }
        )
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            evidence = self.shipping_evidence(Path(raw), cache=cache)

        categories = self.categories(self.bound_data(evidence))
        self.assertIn("codemodel-toolchain-mismatch", categories)

    def test_cache_that_contradicts_the_preset_is_rejected(self) -> None:
        cache = dict(self.shipping_cache)
        cache["SPARK_STRICT_DEPS"] = "OFF"
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            evidence = self.shipping_evidence(Path(raw), cache=cache)
        self.assertIn("codemodel-cache-mismatch", self.categories(self.bound_data(evidence)))

    def test_wrong_configuration_is_rejected(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            with self.assertRaisesRegex(
                inventory.ReplyValidationError, "omits canonical configuration"
            ):
                self.shipping_evidence(Path(raw), configuration="Debug")

    def test_fabricated_target_with_no_declaration_is_rejected(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            evidence = self.shipping_evidence(
                Path(raw), targets=(("SparkEngine", "EXECUTABLE"), ("TotallyInvented", "EXECUTABLE"))
            )
        findings = check_parity.check_codemodel_provenance(self.bound_data(evidence))
        invented = [item for item in findings if item.category == "configured-target-undeclared"]
        self.assertEqual(len(invented), 1)
        self.assertIn("TotallyInvented", invented[0].message)
        self.assertEqual(invented[0].severity, "error")

    def test_required_external_target_references_corroborate_real_dependencies(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            evidence = self.shipping_evidence(
                Path(raw),
                targets=(
                    ("SparkEngine", "EXECUTABLE"),
                    ("Jolt", "STATIC_LIBRARY"),
                    ("TotallyInvented", "STATIC_LIBRARY"),
                ),
            )
        data = self.bound_data(evidence)
        data["cmakeTargetDeclarations"].append({
            "target": "TotallyInvented",
            "kind": "required_reference",
            "file": "CMakeLists.txt",
            "line": 1,
            "conditionFrames": [{
                "id": "CMakeLists.txt:1",
                "branch": 0,
                "branches": ["FALSE"],
            }],
            "definitionScope": [],
            "origin": "required-target-reference",
            "resolved": True,
        })
        findings = check_parity.check_codemodel_provenance(data)
        undeclared = [item for item in findings if item.category == "configured-target-undeclared"]
        self.assertEqual(len(undeclared), 1)
        self.assertIn("TotallyInvented", undeclared[0].message)

    def test_reviewed_fuzz_policy_target_is_only_corroborated_for_validation(self) -> None:
        declarations = inventory.extract_cmake_targets()
        enabled = {"SPARK_ENABLE_FUZZ_POLICY_CHECKS": "ON"}
        reviewed = inventory.reviewed_configured_function_targets(
            declarations, "windows-validation", enabled
        )
        self.assertEqual(reviewed, {"check-fuzz-policy"})
        self.assertEqual(
            inventory.reviewed_configured_function_targets(
                declarations, "windows-shipping", enabled
            ),
            set(),
        )
        self.assertEqual(
            inventory.reviewed_configured_function_targets(
                declarations, "windows-validation", {"SPARK_ENABLE_FUZZ_POLICY_CHECKS": "OFF"}
            ),
            set(),
        )

        forged = copy.deepcopy(declarations)
        for declaration in forged:
            if declaration.get("target") == "check-fuzz-policy":
                declaration["line"] += 1
        self.assertEqual(
            inventory.reviewed_configured_function_targets(forged, "windows-validation", enabled),
            set(),
        )

    def test_reviewed_isa_target_requires_exact_source_record_and_windows_floor(self) -> None:
        declarations = inventory.extract_cmake_targets()
        cache = {
            "SPARK_NATIVE_ARCH": "OFF",
            "SPARK_TOOLCHAIN_CXX_COMPILER_ID": "MSVC",
            "SPARK_TOOLCHAIN_CXX_ARCHITECTURE": "x64",
        }
        for profile in ("windows-shipping", "windows-validation"):
            with self.subTest(profile=profile):
                self.assertEqual(
                    inventory.reviewed_configured_function_targets(declarations, profile, cache),
                    {"CpuFloor_IsaBaseline"},
                )
        for key, changed in (
            ("SPARK_NATIVE_ARCH", "ON"),
            ("SPARK_TOOLCHAIN_CXX_COMPILER_ID", "Clang"),
            ("SPARK_TOOLCHAIN_CXX_ARCHITECTURE", "ARM64"),
        ):
            for value in (None, changed):
                with self.subTest(key=key, value=value):
                    altered = dict(cache)
                    if value is None:
                        altered.pop(key)
                    else:
                        altered[key] = value
                    self.assertEqual(
                        inventory.reviewed_configured_function_targets(declarations, "windows-shipping", altered),
                        set(),
                    )
        self.assertEqual(
            inventory.reviewed_configured_function_targets(declarations, "installed-sdk-consumer", cache), set()
        )
        for key, value in (("line", 50), ("file", "cmake/Invented.cmake"),
                           ("definitionScope", ["unused_function"]), ("target", "Invented")):
            with self.subTest(record_key=key):
                altered = copy.deepcopy(declarations)
                next(item for item in altered if item["target"] == "CpuFloor_IsaBaseline")[key] = value
                self.assertEqual(
                    inventory.reviewed_configured_function_targets(altered, "windows-shipping", cache), set()
                )

    def test_reviewed_isa_target_requires_real_unconditional_root_call(self) -> None:
        declarations = inventory.extract_cmake_targets()
        cache = {
            "SPARK_NATIVE_ARCH": "OFF",
            "SPARK_TOOLCHAIN_CXX_COMPILER_ID": "MSVC",
            "SPARK_TOOLCHAIN_CXX_ARCHITECTURE": "x64",
        }
        source = inventory.CMAKE_ROOT.read_text(encoding="utf-8")
        call = "spark_register_isa_baseline_scan(${SPARK_SHIPPED_IMAGE_TARGETS})"
        self.assertEqual(source.count(call), 1)
        mutations = (
            "", "spark_register_isa_baseline_scan(SparkEngine)",
            f"if(UNKNOWN_GUARD)\n{call}\nendif()",
            f"function(unused)\n{call}\nendfunction()", f"{call}\n{call}",
            "spark_register_isa_baseline_scan(",
        )
        for replacement in mutations:
            with self.subTest(replacement=replacement):
                with mock.patch.object(Path, "read_text", return_value=source.replace(call, replacement)):
                    self.assertEqual(
                        inventory.reviewed_configured_function_targets(declarations, "windows-shipping", cache),
                        set(),
                    )

    def test_reviewed_installed_fps_target_requires_exact_record_and_consumer_cache(self) -> None:
        declarations = inventory.extract_cmake_targets()
        record = next(item for item in declarations if item["target"] == "SparkGameFPSObjects")
        self.assertEqual(record, {
            "target": "SparkGameFPSObjects", "kind": "object_library",
            "file": "GameModules/SparkGameFPS/cmake/InstalledFPS.cmake", "line": 15,
            "conditionFrames": [], "definitionScope": ["spark_add_installed_fps"],
            "origin": "function-template", "resolved": True,
        })
        cache = {
            "CMAKE_GENERATOR": "Visual Studio 17 2022",
            "CMAKE_GENERATOR_PLATFORM": "x64",
            "CMAKE_GENERATOR_TOOLSET": "v143",
        }
        self.assertEqual(
            inventory.reviewed_configured_function_targets(declarations, "installed-sdk-consumer", cache),
            {"SparkGameFPSObjects"},
        )
        for profile in ("windows-shipping", "windows-validation", "", "unknown"):
            with self.subTest(profile=profile):
                self.assertEqual(
                    inventory.reviewed_configured_function_targets(declarations, profile, cache), set()
                )
        for key, changed in (("CMAKE_GENERATOR", "Ninja Multi-Config"),
                             ("CMAKE_GENERATOR_PLATFORM", "ARM64"),
                             ("CMAKE_GENERATOR_TOOLSET", "v142")):
            for value in (None, "", changed):
                with self.subTest(cache_key=key, value=value):
                    altered = dict(cache)
                    if value is None:
                        altered.pop(key)
                    else:
                        altered[key] = value
                    self.assertEqual(
                        inventory.reviewed_configured_function_targets(
                            declarations, "installed-sdk-consumer", altered
                        ), set(),
                    )
        for key, value in (("line", 16), ("file", "cmake/Invented.cmake"),
                           ("target", "Invented"), ("kind", "static_library"),
                           ("definitionScope", []), ("origin", "declaration"),
                           ("conditionFrames", [{"branches": ["FALSE"]}]), ("resolved", False)):
            with self.subTest(record_key=key):
                altered = copy.deepcopy(record)
                altered[key] = value
                self.assertEqual(
                    inventory.reviewed_configured_function_targets(
                        [altered], "installed-sdk-consumer", cache
                    ), set(),
                )
        self.assertEqual(
            inventory.reviewed_configured_function_targets([], "installed-sdk-consumer", cache), set()
        )

    def test_reviewed_installed_fps_target_requires_unconditional_zero_argument_consumer_call(self) -> None:
        declarations = inventory.extract_cmake_targets()
        cache = {
            "CMAKE_GENERATOR": "Visual Studio 17 2022",
            "CMAKE_GENERATOR_PLATFORM": "x64",
            "CMAKE_GENERATOR_TOOLSET": "v143",
        }
        source = (REPO_ROOT / "Tests/PackageSmoke/CMakeLists.txt").read_text(encoding="utf-8")
        call = "spark_add_installed_fps()"
        self.assertEqual(source.count(call), 1)
        for replacement in ("", "spark_add_installed_fps(SparkGameFPSObjects)",
                            f"if(UNKNOWN_GUARD)\n{call}\nendif()",
                            f"function(unused)\n{call}\nendfunction()",
                            f"macro(unused)\n{call}\nendmacro()", f"{call}\n{call}",
                            "# " + call, "spark_add_installed_fps("):
            with self.subTest(replacement=replacement):
                with mock.patch.object(Path, "read_text", return_value=source.replace(call, replacement)):
                    self.assertEqual(
                        inventory.reviewed_configured_function_targets(
                            declarations, "installed-sdk-consumer", cache
                        ), set(),
                    )
        with mock.patch.object(Path, "read_text", side_effect=OSError("missing consumer")):
            self.assertEqual(
                inventory.reviewed_configured_function_targets(
                    declarations, "installed-sdk-consumer", cache
                ), set(),
            )

    def test_in_tree_fps_objects_require_exact_profile_cache_and_declaration(self) -> None:
        record = next(item for item in self.data["cmakeTargetDeclarations"]
                      if item["target"] == "SparkGameFPSObjects")
        for profile, toolset, configuration, modules in (
            ("windows-shipping", "v143,host=x64,version=14.44.35207", "MinSizeRel", "SparkGameFPS"),
            ("windows-validation", "v143", "Release", ""),
        ):
            cache = {
                "CMAKE_GENERATOR": "Visual Studio 17 2022",
                "CMAKE_GENERATOR_PLATFORM": "x64",
                "CMAKE_GENERATOR_TOOLSET": toolset,
                "CMAKE_BUILD_TYPE": configuration,
                "SPARK_TOOLCHAIN_CXX_COMPILER_ID": "MSVC",
                "SPARK_TOOLCHAIN_CXX_ARCHITECTURE": "x64",
                "BUILD_GAME_MODULES": "ON",
                "SPARK_GAME_MODULES": modules,
            }
            with self.subTest(profile=profile):
                reviewed = inventory.reviewed_configured_function_targets
                self.assertEqual(reviewed([record], profile, cache), {"SparkGameFPSObjects"})
                self.assertEqual(reviewed([record], "unknown", cache), set())
                for name in cache:
                    altered = cache.copy()
                    del altered[name]
                    self.assertEqual(reviewed([record], profile, altered), set(), name)
                    altered[name] = "unexpected"
                    self.assertEqual(reviewed([record], profile, altered), set(), name)
                for selector in ("SparkGameRPG", "sparkgamefps", "SparkGameFPS;SparkGameRPG",
                                 "" if modules else "SparkGameFPS"):
                    altered = dict(cache, SPARK_GAME_MODULES=selector)
                    self.assertEqual(reviewed([record], profile, altered), set(), selector)
                for key, value in (("line", 16), ("kind", "static_library"), ("file", "Invented.cmake"),
                                   ("origin", "declaration"), ("definitionScope", []), ("resolved", False),
                                   ("conditionFrames", [{"branches": ["FALSE"]}])):
                    self.assertEqual(reviewed([{**record, key: value}], profile, cache), set(), key)

    def test_in_tree_fps_objects_require_object_library_in_the_file_api_reply(self) -> None:
        for profile, preset, configuration in (
            ("windows-shipping", "windows-shipping", "MinSizeRel"),
            ("windows-validation", "windows-release", "Release"),
        ):
            resolved = inventory.resolve_configure_preset(self.data["cmakePresets"], preset)
            cache = {name: str(value) for name, value in resolved["cacheVariables"].items()}
            cache.setdefault("BUILD_GAME_MODULES", "ON")
            cache.setdefault("SPARK_GAME_MODULES", "")
            for kind in ("OBJECT_LIBRARY", "UTILITY"):
                with self.subTest(profile=profile, kind=kind), tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
                    directory = Path(raw)
                    write_codemodel_reply(
                        directory, source_dir=REPO_ROOT.as_posix(), build_dir=directory.as_posix(),
                        configuration=configuration, cache=cache,
                        targets=(("SparkEngine", "EXECUTABLE"), ("SparkGameFPSObjects", kind)),
                    )
                    write_synthetic_transaction_provenance(directory, profile, repository_root=REPO_ROOT.as_posix())
                    with (
                        synthetic_capture_contract(directory, profile),
                        mock.patch.dict(os.environ, synthetic_ci_environment(), clear=False),
                    ):
                        evidence = inventory.extract_codemodel_targets(directory, profile, "0" * 40)
                    target = next(item for item in evidence["targets"] if item["target"] == "SparkGameFPSObjects")
                    self.assertEqual(target["kind"], kind.lower())
                    findings = check_parity.check_codemodel_provenance(self.bound_data(evidence))
                    self.assertNotIn("configured-target-undeclared", finding_categories(findings))
                    self.assertIn("codemodel-producer-authority-unavailable", finding_categories(findings))
                    mismatches = [item for item in findings if item.category == "configured-target-kind-mismatch"]
                    if kind == "UTILITY":
                        self.assertEqual(len(mismatches), 1)
                        self.assertEqual(mismatches[0].severity, "error")
                        self.assertIn("SparkGameFPSObjects", mismatches[0].message)
                        self.assertIn("object_library", mismatches[0].message)
                    else:
                        self.assertEqual(mismatches, [])

    def test_in_tree_fps_objects_require_the_real_objects_only_invocation(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            evidence = self.shipping_evidence(
                Path(raw), targets=(("SparkEngine", "EXECUTABLE"), ("SparkGameFPSObjects", "OBJECT_LIBRARY")),
            )
        data = self.bound_data(evidence)
        findings = check_parity.check_codemodel_provenance(data)
        self.assertNotIn("configured-target-undeclared", finding_categories(findings))
        self.assertIn("codemodel-producer-authority-unavailable", finding_categories(findings))

        source = (REPO_ROOT / "GameModules/SparkGameFPS/CMakeLists.txt").read_text(encoding="utf-8")
        call = "spark_add_installed_fps(OBJECTS_ONLY)"
        self.assertEqual(source.count(call), 1)
        mutations = [
            source.replace(call, replacement)
            for replacement in ("", "spark_add_installed_fps()", "spark_add_installed_fps(OBJECTS_ONLY EXTRA)",
                                f"if(UNKNOWN_GUARD)\n{call}\nendif()", f"function(unused)\n{call}\nendfunction()",
                                f"macro(unused)\n{call}\nendmacro()", f"{call}\n{call}", "# " + call,
                                "spark_add_installed_fps(")
        ]
        mutations.extend((
            source.replace("SPARK_GAME_FPS_STANDALONE AND", "UNKNOWN_GUARD AND"),
            source.replace("    spark_add_installed_fps()", "    " + call),
            source.replace("    return()", ""),
            source.replace("cmake/InstalledFPS.cmake", "cmake/Invented.cmake"),
            source.replace("$<TARGET_OBJECTS:SparkGameFPSObjects>", "Other.cpp"),
        ))
        record = next(item for item in data["cmakeTargetDeclarations"] if item["target"] == "SparkGameFPSObjects")
        for index, mutated in enumerate(mutations):
            with self.subTest(mutation=index), mock.patch.object(Path, "read_text", return_value=mutated):
                self.assertNotEqual(mutated, source)
                self.assertEqual(inventory.reviewed_configured_function_targets(
                    [record], "windows-shipping", evidence["cacheVariables"]
                ), set())

    def test_real_isa_utility_is_corroborated_without_granting_producer_authority(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            cache = dict(self.shipping_cache)
            cache["SPARK_NATIVE_ARCH"] = "OFF"
            evidence = self.shipping_evidence(
                Path(raw), cache=cache,
                targets=(("SparkEngine", "EXECUTABLE"), ("CpuFloor_IsaBaseline", "UTILITY")),
            )
        findings = check_parity.check_codemodel_provenance(self.bound_data(evidence))
        self.assertNotIn("configured-target-undeclared", finding_categories(findings))
        self.assertIn("codemodel-producer-authority-unavailable", finding_categories(findings))

    def test_caller_asserted_commit_cannot_replace_producer_provenance(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            write_codemodel_reply(
                Path(raw),
                source_dir=Path(REPO_ROOT).as_posix(),
                build_dir=Path(raw).as_posix(),
                cache=self.shipping_cache,
            )
            evidence = inventory.extract_codemodel_targets(
                Path(raw), "windows-shipping", "0" * 40
            )
        self.assertNotIn("assertedSourceCommit", evidence)
        self.assertEqual(evidence["producerProvenance"]["state"], "missing")
        self.assertIn("codemodel-provenance-missing", self.categories(self.bound_data(evidence)))

    def test_commit_mismatch_is_blocking(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            evidence = self.shipping_evidence(Path(raw))
        self.assertIn("codemodel-commit-mismatch", self.categories(self.bound_data(evidence, commit="a" * 40)))

    def test_structural_record_rejects_post_capture_change(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            root = Path(raw)
            write_codemodel_reply(
                root,
                source_dir=Path(REPO_ROOT).as_posix(),
                build_dir=root.as_posix(),
                cache=self.shipping_cache,
            )
            write_synthetic_transaction_provenance(
                root, "windows-shipping", repository_root=Path(REPO_ROOT).as_posix()
            )
            provenance = inventory._provenance_path(root, "windows-shipping")
            record = json.loads(provenance.read_text(encoding="utf-8"))
            record["observed"]["toolset"] = "forged-v143"
            write_json(provenance, record)
            with (
                synthetic_capture_contract(root),
                mock.patch.dict(os.environ, synthetic_ci_environment(), clear=False),
            ):
                evidence = inventory.extract_codemodel_targets(root, "windows-shipping")
        self.assertEqual(evidence["status"], "invalid")
        self.assertIn("observed toolset differs", evidence["rejection"])

    def test_same_job_oidc_cannot_self_attest_producer_record(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            root = Path(raw)
            write_codemodel_reply(
                root,
                source_dir=Path(REPO_ROOT).as_posix(),
                build_dir=root.as_posix(),
                cache=self.shipping_cache,
            )
            write_synthetic_transaction_provenance(
                root, "windows-shipping", repository_root=Path(REPO_ROOT).as_posix()
            )
            environment = synthetic_ci_environment()
            environment.update({
                "ACTIONS_ID_TOKEN_REQUEST_URL": "https://actions.githubusercontent.com/oidc?audience=forged",
                "ACTIONS_ID_TOKEN_REQUEST_TOKEN": "same-job-github-oidc-token",
            })
            with (
                synthetic_capture_contract(root),
                mock.patch.dict(os.environ, environment, clear=True),
            ):
                evidence = inventory.extract_codemodel_targets(root, "windows-shipping")
        self.assertEqual(evidence["status"], "available")
        self.assertEqual(evidence["producerProvenance"]["state"], "unavailable")
        self.assertEqual(
            evidence["producerProvenance"]["authority"],
            inventory._BUILD_MATRIX_EXTERNAL_AUTHORITY,
        )
        categories = self.categories(self.bound_data(evidence))
        self.assertIn("codemodel-producer-authority-unavailable", categories)
        self.assertNotIn("codemodel-producer-authority-unverifiable", categories)

    def test_mutable_inventory_cannot_self_author_verified_producer_state(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            evidence = self.shipping_evidence(Path(raw))
        forged = copy.deepcopy(evidence)
        provenance = forged["producerProvenance"]
        provenance["state"] = "verified"
        provenance["authority"] = "externally-attested"
        provenance["artifactState"] = "externally-attested-post-build"
        categories = self.categories(self.bound_data(forged))
        self.assertIn("codemodel-producer-authority-unverifiable", categories)
        self.assertNotIn("codemodel-producer-authority-unavailable", categories)

    def test_dirty_worktree_evidence_is_blocking(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            evidence = self.shipping_evidence(Path(raw))
        self.assertIn("codemodel-worktree-dirty", self.categories(self.bound_data(evidence, clean=False)))

    def test_evidence_without_repository_provenance_is_refused(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            evidence = self.shipping_evidence(Path(raw))
        data = self.bound_data(evidence)
        data.pop("repository")
        with self.assertRaisesRegex(inventory.InventoryError, "repository provenance"):
            check_parity.run_all_checks(data)


class CodemodelReplyBoundaryTests(unittest.TestCase):
    """Hostile reply trees must be bounded, contained, stable, and provenance-bound."""

    @classmethod
    def setUpClass(cls) -> None:
        cls.data = inventory.build_inventory()
        preset = inventory.resolve_configure_preset(cls.data["cmakePresets"], "windows-shipping")
        cls.shipping_cache = {
            name: str(value) for name, value in preset["cacheVariables"].items()
        }

    def write_complete(self, root: Path) -> Path:
        return write_codemodel_reply(
            root,
            source_dir=Path(REPO_ROOT).as_posix(),
            build_dir=root.as_posix(),
            cache=self.shipping_cache,
        )

    def test_index_jsonfile_cannot_traverse_outside_reply(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            root = self.write_complete(Path(raw))
            reply = root / ".cmake" / "api" / "v1" / "reply"
            write_json(
                reply / "index-0001.json",
                {
                    "objects": [
                        {
                            "kind": "codemodel",
                            "version": {"major": 2},
                            "jsonFile": "../../../../codemodel-v2.json",
                        },
                        {"kind": "cache", "version": {"major": 2}, "jsonFile": "cache-v2.json"},
                    ]
                },
            )
            evidence = inventory.extract_codemodel_targets(root, "windows-shipping")
        self.assertEqual(evidence["status"], "invalid")
        self.assertIn("plain filename", evidence["rejection"])

    def test_target_jsonfile_cannot_traverse_outside_reply(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            root = self.write_complete(Path(raw))
            reply = root / ".cmake" / "api" / "v1" / "reply"
            write_json(
                reply / "codemodel-v2.json",
                {
                    "paths": {"source": Path(REPO_ROOT).as_posix(), "build": root.as_posix()},
                    "configurations": [
                        {
                            "name": "MinSizeRel",
                            "targets": [
                                {"name": "SparkEngine", "jsonFile": "../../../../target-0.json"}
                            ],
                        }
                    ],
                },
            )
            evidence = inventory.extract_codemodel_targets(root, "windows-shipping")
        self.assertEqual(evidence["status"], "invalid")
        self.assertIn("plain filename", evidence["rejection"])

    def test_handwritten_reply_with_caller_sha_reports_every_missing_material_class(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            root = self.write_complete(Path(raw))
            reply = root / ".cmake" / "api" / "v1" / "reply"
            write_json(
                reply / "codemodel-v2.json",
                {
                    "paths": {},
                    "configurations": [
                        {
                            "name": "MinSizeRel",
                            "targets": [{"name": "SparkEngine", "jsonFile": "target-0.json"}],
                        }
                    ],
                },
            )
            write_json(reply / "cache-v2.json", {"entries": []})
            evidence = inventory.extract_codemodel_targets(
                root, "windows-shipping", "0" * 40
            )
        data = copy.deepcopy(self.data)
        data["repository"] = {
            "root": Path(REPO_ROOT).as_posix(),
            "commit": "0" * 40,
            "clean": True,
        }
        data["configuredTargetEvidence"] = [evidence]
        categories = finding_categories(check_parity.check_codemodel_provenance(data))
        self.assertEqual(evidence["status"], "invalid")
        self.assertNotIn("assertedSourceCommit", evidence)
        self.assertIn("no valid id", evidence["rejection"])
        self.assertEqual(categories, {"codemodel-provenance-unavailable"})

    def test_reply_change_after_capture_invalidates_provenance(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            root = self.write_complete(Path(raw))
            write_synthetic_transaction_provenance(
                root, "windows-shipping", repository_root=Path(REPO_ROOT).as_posix()
            )
            reply = root / ".cmake" / "api" / "v1" / "reply"
            write_json(reply / "target-0.json", {"name": "SparkEngine", "type": "STATIC_LIBRARY"})
            evidence = inventory.extract_codemodel_targets(root, "windows-shipping")
        self.assertEqual(evidence["status"], "invalid")
        self.assertRegex(
            evidence["rejection"],
            "content changed|provenance|target|changed while replies were read",
        )

    def test_posthoc_capture_is_explicitly_forbidden(self) -> None:
        with self.assertRaisesRegex(inventory.InventoryError, "post-hoc provenance capture is forbidden"):
            inventory.capture_codemodel_provenance(Path("unused"), "windows-shipping")

    def test_hardlinked_reply_file_is_rejected(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            root = self.write_complete(Path(raw))
            reply = root / ".cmake" / "api" / "v1" / "reply"
            target = reply / "target-0.json"
            outside = root / "outside-target.json"
            target.replace(outside)
            try:
                os.link(outside, target)
            except OSError as error:
                self.skipTest(f"hard links unavailable: {error}")
            evidence = inventory.extract_codemodel_targets(root, "windows-shipping")
        self.assertEqual(evidence["status"], "invalid")
        self.assertIn("hard links", evidence["rejection"])

    def test_symlink_or_reparse_reply_file_is_rejected(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            root = self.write_complete(Path(raw))
            reply = root / ".cmake" / "api" / "v1" / "reply"
            target = reply / "target-0.json"
            outside = root / "outside-target.json"
            target.replace(outside)
            try:
                target.symlink_to(outside)
            except OSError as error:
                self.skipTest(f"symlinks unavailable: {error}")
            evidence = inventory.extract_codemodel_targets(root, "windows-shipping")
        self.assertEqual(evidence["status"], "invalid")
        self.assertRegex(evidence["rejection"], "symlink|reparse")

    def test_non_regular_reply_entry_is_rejected(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            root = self.write_complete(Path(raw))
            target = root / ".cmake" / "api" / "v1" / "reply" / "target-0.json"
            target.unlink()
            target.mkdir()
            evidence = inventory.extract_codemodel_targets(root, "windows-shipping")
        self.assertEqual(evidence["status"], "invalid")
        self.assertIn("not a regular file", evidence["rejection"])

    def test_reply_count_and_file_size_bounds_are_enforced(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            root = self.write_complete(Path(raw))
            with mock.patch.object(inventory, "_MAX_REPLY_FILES", 3):
                count_evidence = inventory.extract_codemodel_targets(root, "windows-shipping")
            with mock.patch.object(inventory, "_MAX_INDEX_BYTES", 8):
                size_evidence = inventory.extract_codemodel_targets(root, "windows-shipping")
        self.assertEqual(count_evidence["status"], "invalid")
        self.assertIn("above", count_evidence["rejection"])
        self.assertEqual(size_evidence["status"], "invalid")
        self.assertIn("above", size_evidence["rejection"])

    def test_json_depth_and_shape_bounds_are_enforced(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            root = self.write_complete(Path(raw))
            reply = root / ".cmake" / "api" / "v1" / "reply"
            nested: Any = None
            for _ in range(inventory._MAX_JSON_DEPTH + 2):
                nested = [nested]
            write_json(reply / "cache-v2.json", {"entries": [], "nested": nested})
            depth_evidence = inventory.extract_codemodel_targets(root, "windows-shipping")
            write_json(reply / "index-0001.json", {"objects": {}})
            shape_evidence = inventory.extract_codemodel_targets(root, "windows-shipping")
        self.assertEqual(depth_evidence["status"], "invalid")
        self.assertIn("JSON-depth", depth_evidence["rejection"])
        self.assertEqual(shape_evidence["status"], "invalid")
        self.assertIn("JSON array", shape_evidence["rejection"])

    def test_json_numeric_overflow_and_lone_surrogate_are_rejected(self) -> None:
        with self.assertRaisesRegex(inventory.ReplyValidationError, "non-finite"):
            inventory._decode_bounded_json(b'{"value":1e999}', "probe")
        with self.assertRaisesRegex(inventory.ReplyValidationError, "invalid Unicode"):
            inventory._decode_bounded_json(b'{"value":"\\ud800"}', "probe")

    def test_reply_directory_is_enumerated_once(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            root = self.write_complete(Path(raw))
            with mock.patch.object(inventory.os, "scandir", wraps=inventory.os.scandir) as scandir:
                evidence = inventory.extract_codemodel_targets(root, "windows-shipping")
        self.assertEqual(evidence["status"], "available")
        self.assertEqual(scandir.call_count, 1)

    def test_reply_snapshot_ignores_unrelated_ancestor_sibling_activity(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            root = self.write_complete(Path(raw))
            snapshot = inventory._snapshot_reply_directory(root, "windows-shipping")
            self.assertIsNotNone(snapshot)
            assert snapshot is not None
            sibling = Path(raw).parent / f".build-matrix-unrelated-{uuid.uuid4().hex}"
            try:
                sibling.write_text("unrelated", encoding="utf-8")
                snapshot.assert_stable()
            finally:
                sibling.unlink(missing_ok=True)
                snapshot.close()

    def test_reply_snapshot_rejects_reply_directory_membership_change(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            root = self.write_complete(Path(raw))
            snapshot = inventory._snapshot_reply_directory(root, "windows-shipping")
            self.assertIsNotNone(snapshot)
            assert snapshot is not None
            reply = root / ".cmake" / "api" / "v1" / "reply"
            try:
                write_json(reply / "unexpected.json", {"unexpected": True})
                with self.assertRaisesRegex(
                    inventory.ConcurrentReplyUpdate, "reply directory changed"
                ):
                    snapshot.assert_stable()
            finally:
                snapshot.close()

    def test_file_replacement_between_snapshot_and_open_is_rejected(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            root = self.write_complete(Path(raw))
            original_open = inventory.os.open
            replaced = False

            def swapping_open(path: Any, flags: int, *args: Any, **kwargs: Any) -> int:
                nonlocal replaced
                candidate = Path(path)
                if candidate.name == "target-0.json" and not replaced:
                    replaced = True
                    candidate.write_text(
                        json.dumps({"name": "SparkEngine", "type": "STATIC_LIBRARY"}),
                        encoding="utf-8",
                    )
                return original_open(path, flags, *args, **kwargs)

            with mock.patch.object(inventory.os, "open", side_effect=swapping_open):
                evidence = inventory.extract_codemodel_targets(root, "windows-shipping")
        self.assertEqual(evidence["status"], "invalid")
        self.assertRegex(evidence["rejection"], "replaced|changed")

    def test_same_size_reply_rewrite_is_rejected(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            directory = Path(raw)
            path = directory / "x.json"
            path.write_bytes(b'{"v":"AAAA"}')
            metadata = os.lstat(path)
            snapshot = inventory._ReplySnapshot(
                directory,
                directory,
                inventory._directory_stat_token(os.lstat(directory)),
                {
                    "x.json": inventory._ReplyFile(
                        path,
                        inventory._stat_token(metadata),
                        metadata.st_size,
                    )
                },
                {"x.json"},
            )
            path.write_bytes(b'{"v":"BBBB"}')
            with self.assertRaisesRegex(inventory.ReplyValidationError, "changed"):
                snapshot.read_json("x.json", 100, "probe")

    def test_standalone_json_read_ignores_unrelated_parent_sibling_activity(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            directory = Path(raw)
            path = directory / "inventory.json"
            write_json(path, {"schemaVersion": 3})
            original_read = inventory.os.read
            mutated = False

            def create_sibling_then_read(descriptor: int, size: int) -> bytes:
                nonlocal mutated
                if not mutated:
                    mutated = True
                    (directory / "unrelated.tmp").write_text("unrelated", encoding="utf-8")
                return original_read(descriptor, size)

            with mock.patch.object(inventory.os, "read", side_effect=create_sibling_then_read):
                decoded = inventory._read_bounded_json_file(path, 1024, "inventory")
        self.assertTrue(mutated)
        self.assertEqual(decoded, {"schemaVersion": 3})

    def test_standalone_json_read_still_requires_parent_directory_identity(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            directory = Path(raw)
            token = inventory._directory_stat_token(os.lstat(directory))
            snapshot = inventory._ReplySnapshot(
                directory,
                directory,
                token,
                {},
                set(),
                require_directory_quiescence=False,
            )
            timestamp_only_change = (*token[:3], token[3] + 1, token[4] + 1, token[5])
            with mock.patch.object(
                inventory, "_directory_token", return_value=timestamp_only_change
            ):
                snapshot.assert_stable()

            replaced_parent = (token[0], token[1] + 1, *token[2:])
            with mock.patch.object(inventory, "_directory_token", return_value=replaced_parent):
                with self.assertRaisesRegex(
                    inventory.ConcurrentReplyUpdate, "reply directory changed"
                ):
                    snapshot.assert_stable()

    def test_random_atomic_temp_ignores_predictable_hardlink(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            directory = Path(raw)
            baseline = directory / "baseline.json"
            output = directory / "report.json"
            predictable = directory / "report.json.tmp"
            baseline.write_bytes(b"old")
            try:
                os.link(baseline, predictable)
            except OSError as error:
                self.skipTest(f"hard links unavailable: {error}")
            inventory._write_atomic(output, b"new")
            self.assertEqual(baseline.read_bytes(), b"old")
            self.assertEqual(output.read_bytes(), b"new")
            self.assertFalse(os.path.samefile(baseline, output))

    def test_atomic_publication_rejects_same_content_file_substitution(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            directory = Path(raw)
            output = directory / "report.json"
            original_replace = inventory.os.replace
            substituted = False

            def substituting_replace(source: Any, destination: Any) -> None:
                nonlocal substituted
                original_replace(source, destination)
                if not substituted:
                    substituted = True
                    impostor = directory / "impostor.json"
                    impostor.write_bytes(b"new")
                    original_replace(impostor, destination)

            with mock.patch.object(inventory.os, "replace", side_effect=substituting_replace):
                with self.assertRaisesRegex(inventory.InventoryError, "verified temporary file"):
                    inventory._write_atomic(output, b"new")

    @unittest.skipUnless(os.name == "nt", "junction probe is Windows-specific")
    def test_ancestor_junction_is_rejected(self) -> None:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as raw:
            root = Path(raw)
            outside = root / "outside"
            (outside / "build").mkdir(parents=True)
            junction = root / "trusted-root"
            completed = subprocess.run(
                ["cmd", "/c", "mklink", "/J", str(junction), str(outside)],
                capture_output=True,
                text=True,
                check=False,
            )
            if completed.returncode != 0:
                self.skipTest(completed.stderr.strip() or completed.stdout.strip())
            try:
                with self.assertRaisesRegex(inventory.ReplyValidationError, "reparse"):
                    inventory._validate_directory_chain(junction / "build", "probe")
            finally:
                subprocess.run(
                    ["cmd", "/c", "rmdir", str(junction)],
                    capture_output=True,
                    check=True,
                )


class PresetSemanticsTests(unittest.TestCase):
    """CMake's own inheritance and linkage rules, not a convenient approximation."""

    def presets(self, **overrides: Any) -> dict[str, Any]:
        base = {
            "presetsVersion": 6,
            "configurePresets": [
                {"name": "hidden-base", "hidden": True, "binaryDir": "${sourceDir}/build/${presetName}",
                 "cacheVariables": {"BUILD_TESTS": "ON"}},
                {"name": "first", "hidden": True, "generator": "Ninja",
                 "cacheVariables": {"SHARED": "FROM_FIRST", "ONLY_FIRST": "1"}},
                {"name": "second", "hidden": True, "generator": "Visual Studio 17 2022",
                 "cacheVariables": {"SHARED": "FROM_SECOND", "ONLY_SECOND": "1"}},
                {"name": "child", "inherits": ["first", "second", "hidden-base"],
                 "binaryDir": "${sourceDir}/build/${presetName}"},
            ],
            "buildPresets": [{"name": "child", "configurePreset": "child", "hidden": False}],
            "testPresets": [],
            "packagePresets": [],
        }
        base.update(overrides)
        return base

    def test_earlier_parent_wins_per_cmake_semantics(self) -> None:
        resolved = inventory.resolve_configure_preset(self.presets(), "child")
        # cmake-presets(7): "the earlier preset in the inherits array will be preferred".
        self.assertEqual(resolved["cacheVariables"]["SHARED"], "FROM_FIRST")
        self.assertEqual(resolved["generator"], "Ninja")
        self.assertEqual(resolved["cacheVariables"]["ONLY_SECOND"], "1")
        self.assertEqual(resolved["cacheVariables"]["BUILD_TESTS"], "ON")

    def test_non_inherited_fields_are_not_inherited(self) -> None:
        resolved = inventory.resolve_configure_preset(self.presets(), "child")
        self.assertFalse(resolved["hidden"])
        self.assertEqual(resolved["name"], "child")

    def test_string_inherits_is_one_element_list(self) -> None:
        presets = self.presets(
            configurePresets=[
                {"name": "base", "hidden": True, "binaryDir": "b", "cacheVariables": {"A": "1"}},
                {"name": "leaf", "inherits": "base", "binaryDir": "b2"},
            ]
        )
        resolved = inventory.resolve_configure_preset(presets, "leaf")
        self.assertEqual(resolved["cacheVariables"]["A"], "1")

    def test_null_cache_variable_unsets_an_inherited_value(self) -> None:
        presets = self.presets(
            configurePresets=[
                {"name": "base", "hidden": True, "binaryDir": "b", "cacheVariables": {"A": "1"}},
                {"name": "leaf", "inherits": "base", "binaryDir": "b2", "cacheVariables": {"A": None}},
            ]
        )
        self.assertNotIn("A", inventory.resolve_configure_preset(presets, "leaf")["cacheVariables"])

    def test_inheritance_cycle_fails_closed(self) -> None:
        presets = self.presets(
            configurePresets=[
                {"name": "a", "inherits": "b", "binaryDir": "x"},
                {"name": "b", "inherits": "a", "binaryDir": "y"},
            ]
        )
        with self.assertRaisesRegex(inventory.InventoryError, "cycle"):
            inventory.resolve_configure_preset(presets, "a")

    def test_binary_dir_is_inventoried_and_preset_scoped(self) -> None:
        presets = inventory.extract_cmake_presets()
        base = next(item for item in presets["configurePresets"] if item["name"] == "default")
        self.assertEqual(base["binaryDir"], "${sourceDir}/build/${presetName}")
        shipping = inventory.resolve_configure_preset(presets, "windows-shipping")
        # ${presetName} expands in the inheriting preset's context, so twenty
        # presets sharing one inherited string are twenty distinct directories.
        self.assertEqual(shipping["resolvedBinaryDir"], "${sourceDir}/build/windows-shipping")
        release = inventory.resolve_configure_preset(presets, "windows-release")
        self.assertNotEqual(shipping["resolvedBinaryDir"], release["resolvedBinaryDir"])

    def test_live_presets_have_no_binary_dir_collision(self) -> None:
        findings = check_parity.check_preset_binary_dirs(inventory.extract_cmake_presets())
        self.assertEqual(
            [item for item in findings if item.category == "preset-binary-dir-collision"], []
        )

    def test_colliding_binary_dirs_are_blocking(self) -> None:
        presets = self.presets(
            configurePresets=[
                {"name": "one", "binaryDir": "${sourceDir}/build/shared"},
                {"name": "two", "binaryDir": "${sourceDir}/build/shared"},
            ],
            buildPresets=[
                {"name": "one", "configurePreset": "one"},
                {"name": "two", "configurePreset": "two"},
            ],
        )
        findings = check_parity.check_preset_binary_dirs(presets)
        collisions = [item for item in findings if item.category == "preset-binary-dir-collision"]
        self.assertEqual(len(collisions), 1)
        self.assertEqual(collisions[0].severity, "error")

    def test_preset_without_binary_dir_is_blocking(self) -> None:
        presets = self.presets(
            configurePresets=[{"name": "one", "generator": "Ninja"}],
            buildPresets=[{"name": "one", "configurePreset": "one"}],
        )
        findings = check_parity.check_preset_binary_dirs(presets)
        self.assertIn("preset-missing-binary-dir", {item.category for item in findings})

    def test_build_preset_naming_a_phantom_configure_is_blocking(self) -> None:
        presets = self.presets(
            buildPresets=[{"name": "ghost", "configurePreset": "does-not-exist", "hidden": False}]
        )
        findings = check_parity.check_dependent_preset_linkage(presets)
        self.assertIn("dependent-preset-phantom-configure", {item.category for item in findings})
        self.assertTrue(all(item.severity == "error" for item in findings))

    def test_build_preset_naming_a_hidden_configure_is_blocking(self) -> None:
        presets = self.presets(
            buildPresets=[{"name": "hid", "configurePreset": "hidden-base", "hidden": False}]
        )
        findings = check_parity.check_dependent_preset_linkage(presets)
        self.assertIn("dependent-preset-hidden-configure", {item.category for item in findings})

    def test_live_dependent_presets_all_link(self) -> None:
        self.assertEqual(
            check_parity.check_dependent_preset_linkage(inventory.extract_cmake_presets()), []
        )


class OptionActivationTests(unittest.TestCase):
    """A branch the context never takes is not this context's configuration surface."""

    def effective(self, text: str) -> list[dict[str, Any]]:
        declarations = inventory.extract_cmake_options_text(text, "synthetic/CMakeLists.txt")
        return inventory.effective_cmake_options(declarations)

    def test_lone_option_in_inactive_branch_is_not_a_windows_blocker(self) -> None:
        effective = self.effective(
            textwrap.dedent(
                """\
                if(MSVC)
                  add_compile_options(/W4)
                elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
                  option(ENABLE_LTO "Link-time optimization" ON)
                endif()
                """
            )
        )
        self.assertEqual(len(effective), 1)
        self.assertEqual(effective[0]["name"], "ENABLE_LTO")
        self.assertEqual(effective[0]["status"], "platform-inactive")
        self.assertEqual(effective[0]["activeDeclarationCount"], 0)
        # It must not reach the SparkBuild comparison at all.
        findings = check_parity.check_sparkbuild_vs_cmake(check_parity._active_options(effective), [], [])
        self.assertEqual(findings, [])

    def test_live_enable_lto_is_active_for_every_toolchain(self) -> None:
        # ENABLE_LTO used to be declared only inside
        # `elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang|AppleClang|IntelLLVM")`,
        # so on Windows/MSVC it was a branch this context never takes. The
        # release-readiness sweep moved the declaration to CMakeLists.txt:357 at
        # top level and made MSVC gate /GL and /LTCG on it
        # (CMakeLists.txt:369 and :381), because installed-SDK consumers need a
        # toolset-portable SparkEngineLib.lib built with ENABLE_LTO=OFF. It is
        # therefore real Windows configuration surface now and must be compared
        # against SparkBuild instead of excused as platform-inactive.
        data = inventory.build_inventory()
        options = {item["name"]: item for item in data["cmakeOptions"]}
        self.assertEqual(options["ENABLE_LTO"]["status"], "active")
        self.assertEqual(options["ENABLE_LTO"]["declarationCount"], 1)
        self.assertEqual(options["ENABLE_LTO"]["activeDeclarationCount"], 1)
        # Active because it is unconditional, not because a condition was
        # guessed: the single declaration carries no frame and no function scope.
        declaration = next(
            item for item in data["allCmakeOptionDeclarations"] if item["name"] == "ENABLE_LTO"
        )
        self.assertEqual(declaration["conditionFrames"], [])
        self.assertEqual(declaration["definitionScope"], [])
        # And it really does reach the SparkBuild comparison it used to skip.
        self.assertIn(
            "ENABLE_LTO",
            {item["name"] for item in check_parity._active_options(data["cmakeOptions"])},
        )

    def test_active_branch_option_is_still_compared(self) -> None:
        effective = self.effective(
            textwrap.dedent(
                """\
                if(WIN32)
                  option(ENABLE_D3D11 "Direct3D 11" ON)
                endif()
                """
            )
        )
        self.assertEqual(effective[0]["status"], "active")
        findings = check_parity.check_sparkbuild_vs_cmake(check_parity._active_options(effective), [], [])
        self.assertEqual([item.category for item in findings], ["cmake-only"])

    def test_undecidable_condition_is_blocking_not_assumed(self) -> None:
        effective = self.effective(
            textwrap.dedent(
                """\
                if(SOME_PROBED_FEATURE_WE_CANNOT_KNOW)
                  option(ENABLE_MYSTERY "Mystery" ON)
                endif()
                """
            )
        )
        self.assertEqual(effective[0]["status"], "indeterminate")
        findings = check_parity.check_option_resolution(effective)
        self.assertEqual(len(findings), 1)
        self.assertEqual(findings[0].category, "option-condition-indeterminate")
        self.assertEqual(findings[0].severity, "error")

    def test_kleene_logic_does_not_collapse_unknowns(self) -> None:
        self.assertIs(inventory._evaluate_condition("UNKNOWN_VAR AND UNIX"), False)
        self.assertIsNone(inventory._evaluate_condition("UNKNOWN_VAR AND WIN32"))
        self.assertIs(inventory._evaluate_condition("UNKNOWN_VAR OR WIN32"), True)
        self.assertIsNone(inventory._evaluate_condition("UNKNOWN_VAR OR UNIX"))
        self.assertIs(inventory._evaluate_condition('CMAKE_CXX_COMPILER_ID STREQUAL "MSVC"'), True)
        self.assertIs(inventory._evaluate_condition("NOT (UNIX OR APPLE)"), True)

    def test_unparseable_condition_raises_rather_than_guessing(self) -> None:
        for expression in ("(WIN32", "NOT", "", "WIN32 STREQUAL"):
            with self.subTest(expression=expression):
                with self.assertRaises(inventory.InventoryError):
                    inventory._evaluate_condition(expression)


class UnreadOptionTests(unittest.TestCase):
    """CI-120: a declared option that nothing consumes is an unused option and fails."""

    def unread(self, cmake_text: str, template_text: str = "") -> list[check_parity.Finding]:
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as directory:
            cmake_file = Path(directory) / "CMakeLists.txt"
            cmake_file.write_text(textwrap.dedent(cmake_text), encoding="utf-8")
            template = Path(directory) / "Config.h.in"
            template.write_text(template_text, encoding="utf-8")
            declarations = inventory.extract_cmake_options_text(
                cmake_file.read_text(encoding="utf-8"), "synthetic/CMakeLists.txt"
            )
            reads = inventory.extract_cmake_option_reads(declarations, [cmake_file], [template])
        return check_parity.check_unread_options(declarations, reads)

    def test_declaration_nobody_reads_is_blocking(self) -> None:
        findings = self.unread(
            """\
            option(ENABLE_USED "Used" ON)
            option(ENABLE_NOBODY_READS "Declared but never consumed" ON)
            if(ENABLE_USED)
              set(ENABLE_NOBODY_READS OFF)
            endif()
            """
        )
        self.assertEqual([finding.category for finding in findings], ["declared-option-unread"])
        self.assertEqual(findings[0].severity, "error")
        self.assertIn("ENABLE_NOBODY_READS", findings[0].message)
        self.assertIn("synthetic/CMakeLists.txt:2", findings[0].detail)

    def test_every_consumer_form_counts_as_a_read(self) -> None:
        findings = self.unread(
            """\
            option(ENABLE_IF "if" ON)
            option(SPARK_DEREF "deref" ON)
            option(BUILD_GENEX "genex" ON)
            option(ENABLE_FORWARDED "forwarded" ON)
            option(ENABLE_DEPENDENCY "dependency" ON)
            option(SPARK_TEMPLATE "template" ON)
            if(ENABLE_IF)
            endif()
            message(STATUS "${SPARK_DEREF}")
            target_compile_definitions(x PRIVATE $<$<BOOL:${BUILD_GENEX}>:GENEX>)
            add_test(NAME t COMMAND cmake -DENABLE_FORWARDED=OFF)
            cmake_dependent_option(ENABLE_DEPENDENT "d" ON "ENABLE_DEPENDENCY" OFF)
            if(ENABLE_DEPENDENT)
            endif()
            """,
            "#cmakedefine SPARK_TEMPLATE\n",
        )
        self.assertEqual(findings, [])

    def test_names_outside_the_guarded_namespaces_are_not_checked(self) -> None:
        self.assertEqual(self.unread('option(MY_UNREAD_TOGGLE "Unread" ON)\n'), [])

    def test_repository_reads_are_recorded_and_no_declared_option_is_unread(self) -> None:
        data = inventory.build_inventory()
        self.assertIn("ENABLE_LTO", data["cmakeOptionReads"])
        findings = check_parity.check_unread_options(
            data["allCmakeOptionDeclarations"], data["cmakeOptionReads"]
        )
        # The inert ENABLE_GRAPHICS was deleted; CI's pending-authority validator
        # accepts no blocking finding besides the external codemodel authority.
        self.assertEqual([finding.message for finding in findings], [])

    def test_inventory_without_read_record_is_rejected(self) -> None:
        data = copy.deepcopy(inventory.build_inventory())
        data.pop("cmakeOptionReads")
        with self.assertRaisesRegex(inventory.InventoryError, "required fields"):
            check_parity.run_all_checks(data)


class TargetInventoryTests(unittest.TestCase):
    """Module targets are inventoried; templates and unknowns are not invented."""

    @classmethod
    def setUpClass(cls) -> None:
        cls.declarations = inventory.extract_cmake_targets()
        cls.targets = {item["target"]: item for item in inventory.aggregate_cmake_targets(cls.declarations)}

    def test_cmake_module_target_is_inventoried(self) -> None:
        # imgui is declared only in cmake/BuildImGui.cmake and is linked by four
        # executables; a CMakeLists-only scan cannot see it at all.
        self.assertIn("imgui", self.targets)
        entry = self.targets["imgui"]
        self.assertTrue(entry["buildable"])
        self.assertEqual(entry["kind"], "static_library")
        self.assertTrue(all("BuildImGui.cmake" in item["file"] for item in entry["declarations"]))

    def test_component_library_targets_are_inventoried_but_not_claimed_buildable(self) -> None:
        for name in ("SparkCore", "SparkUtils", "SparkECS", "SparkGraphics", "SparkPhysics",
                     "SparkAudio", "SparkAI", "SparkAnimation", "SparkNetworking"):
            self.assertIn(name, self.targets, f"{name} missing from the target inventory")
            entry = self.targets[name]
            self.assertEqual(entry["origins"], ["function-template"])
            self.assertFalse(
                entry["buildable"],
                f"{name} is declared inside an uninvoked function and must not read as a build product",
            )

    def test_wrapper_created_targets_are_resolved(self) -> None:
        for name in ("SparkValidPluginFixture", "SparkForwardMinorPluginFixture"):
            self.assertIn(name, self.targets)
            self.assertTrue(self.targets[name]["buildable"])
            self.assertIn("wrapper-call", self.targets[name]["origins"])

    def test_starter_module_loop_has_ten_concrete_shared_libraries(self) -> None:
        expected = {
            "Blank3D", "Cinematic", "EmptyProject", "FPSStarter", "MMOStarter",
            "MultiplayerArena", "PlatformerKit", "RPGStarter", "ThirdPersonStarter", "TopDownStarter",
        }
        starters = {name for name in self.targets if name.startswith("SparkStarter_")}
        self.assertEqual(starters, {"SparkStarter_" + name for name in expected})
        for name in starters:
            self.assertTrue(self.targets[name]["buildable"])
            self.assertEqual(self.targets[name]["kind"], "shared_library")
            self.assertEqual(self.targets[name]["origins"], ["wrapper-call"])

    def test_wrapper_loop_rejects_dynamic_or_ambiguous_assignments(self) -> None:
        source = """function(add_game target)
    add_library(${target} SHARED game.cpp)
endfunction()
if(ENABLE_EDITOR)
    foreach(item IN ITEMS One Two)
        set(alias Starter_${item})
        add_game(${alias})
    endforeach()
endif()
"""
        with tempfile.TemporaryDirectory(dir=TEST_TEMP_ROOT) as directory:
            path = Path(directory) / "CMakeLists.txt"

            def calls(text):
                path.write_text(text, encoding="utf-8")
                return [item for item in inventory.extract_cmake_targets([path]) if item["origin"] == "wrapper-call"]

            resolved = calls(source)
            self.assertEqual([item["target"] for item in resolved], ["Starter_One", "Starter_Two"])
            self.assertTrue(all(item["conditionFrames"][0]["branches"] == ["ENABLE_EDITOR"] for item in resolved))
            for original, changed in (
                ("One Two", "One ${item_list}"),
                ("IN ITEMS One Two", "IN LISTS items"),
                ("Starter_${item}", "Starter_${other}"),
                ("Starter_${item}", "[[Starter_${item}]]"),
                ("set(alias Starter_${item})", "if(READY)\nset(alias Starter_${item})\nendif()"),
                ("add_game(${alias})", "unset(alias)\nadd_game(${alias})"),
            ):
                with self.subTest(changed=changed):
                    result = calls(source.replace(original, changed))
                    self.assertEqual([(item["target"], item["resolved"]) for item in result], [("${alias}", False)])

    def test_required_external_targets_are_corroborated_without_becoming_products(self) -> None:
        for target in ("Jolt", "angelscript"):
            with self.subTest(target=target):
                self.assertIn(target, self.targets)
                self.assertFalse(self.targets[target]["buildable"])
                self.assertEqual(
                    self.targets[target]["origins"], ["required-target-reference"]
                )
                admitted_profiles = {
                    profile
                    for profile in (
                        "installed-sdk-consumer",
                        "windows-shipping",
                        "windows-validation",
                    )
                    if target in inventory.reviewed_required_target_references(
                        self.declarations,
                        profile,
                        {
                            "ENABLE_ANGELSCRIPT": "ON",
                            "SPARK_STRICT_DEPS": "ON",
                        },
                    )
                }
                expected_profiles = (
                    {"windows-shipping", "windows-validation"}
                    if target == "Jolt"
                    else {"windows-validation"}
                )
                self.assertEqual(admitted_profiles, expected_profiles)
                mutations = {
                    "line": lambda record: record.__setitem__("line", record["line"] + 1),
                    "file": lambda record: record.__setitem__("file", "cmake/Hostile.cmake"),
                    "conditionFrames": lambda record: record.__setitem__("conditionFrames", []),
                    "origin": lambda record: record.__setitem__("origin", "declaration"),
                    "resolved": lambda record: record.__setitem__("resolved", False),
                    "definitionScope": lambda record: record.__setitem__(
                        "definitionScope", ["hostile_wrapper"]
                    ),
                }
                for field, mutate in mutations.items():
                    with self.subTest(target=target, mutated_field=field):
                        tampered = copy.deepcopy(self.declarations)
                        reference = next(
                            item
                            for item in tampered
                            if item.get("target") == target
                            and item.get("origin") == "required-target-reference"
                        )
                        mutate(reference)
                        self.assertNotIn(
                            target,
                            inventory.reviewed_required_target_references(
                                tampered,
                                next(iter(expected_profiles)),
                                {
                                    "ENABLE_ANGELSCRIPT": "ON",
                                    "SPARK_STRICT_DEPS": "ON",
                                },
                            ),
                        )
                if target == "angelscript":
                    self.assertNotIn(
                        target,
                        inventory.reviewed_required_target_references(
                            self.declarations,
                            "windows-validation",
                            {
                                "ENABLE_ANGELSCRIPT": "OFF",
                                "SPARK_STRICT_DEPS": "ON",
                            },
                        ),
                    )
                else:
                    self.assertNotIn(
                        target,
                        inventory.reviewed_required_target_references(
                            self.declarations,
                            "windows-shipping",
                            {
                                "ENABLE_ANGELSCRIPT": "OFF",
                                "SPARK_STRICT_DEPS": "OFF",
                            },
                        ),
                    )
                products = [{
                    "target": target,
                    "kind": "static_library",
                    "buildProfile": "windows-shipping",
                    "applicability": "required",
                }]
                findings = check_parity.check_stable_v1_targets(
                    list(self.targets.values()), products
                )
                self.assertEqual(
                    [item.category for item in findings], ["missing-target"]
                )

    def test_unreviewed_third_party_cmake_inputs_are_not_admitted(self) -> None:
        tracked = "\n".join((
            "CMakeLists.txt",
            "ThirdParty/Hostile/CMakeLists.txt",
            "ThirdParty/Physics/JoltPhysics/Jolt/Jolt.cmake",
        )) + "\n"
        completed = subprocess.CompletedProcess(
            ["git", "ls-files"], 0, stdout=tracked, stderr=""
        )
        with mock.patch.object(inventory.subprocess, "run", return_value=completed):
            paths = inventory._git_ls_files("*CMakeLists.txt", "*.cmake")
        relative = {path.relative_to(inventory.REPO_ROOT).as_posix() for path in paths}

        self.assertIn("CMakeLists.txt", relative)
        self.assertNotIn("ThirdParty/Physics/JoltPhysics/Jolt/Jolt.cmake", relative)
        self.assertNotIn("ThirdParty/Hostile/CMakeLists.txt", relative)

    def test_imported_target_is_not_a_build_product(self) -> None:
        self.assertIn("OpenGL::GL", self.targets)
        self.assertFalse(self.targets["OpenGL::GL"]["buildable"])
        self.assertEqual(self.targets["OpenGL::GL"]["kind"], "imported")

    def test_unresolvable_target_name_is_reported_not_dropped(self) -> None:
        unresolved = [item for item in self.declarations if not item.get("resolved", True)]
        self.assertTrue(unresolved, "an unresolvable target name must be recorded, not skipped")
        findings = check_parity.check_target_declaration_resolution(self.declarations)
        self.assertIn("target-name-unresolved", {item.category for item in findings})

    def test_a_module_only_product_would_be_found(self) -> None:
        # Proves the widened scan is load-bearing: the same declaration seen
        # only through a .cmake module still satisfies a stable-v1 product.
        products = [{"target": "imgui", "kind": "static_library", "buildProfile": "windows-shipping",
                     "applicability": "required"}]
        aggregated = list(self.targets.values())
        self.assertEqual(check_parity.check_stable_v1_targets(aggregated, products), [])


class SharedProductBlockingTests(unittest.TestCase):
    """A shared product is supported surface: missing it may never read clean."""

    @classmethod
    def setUpClass(cls) -> None:
        cls.data = inventory.build_inventory()

    def test_shared_product_severity_is_error(self) -> None:
        self.assertEqual(check_parity._product_severity({"applicability": "shared"}), "error")
        self.assertEqual(check_parity._product_severity({"applicability": "required"}), "error")

    def test_missing_shared_product_blocks_and_report_is_not_clean(self) -> None:
        products = [
            {"target": "AbsentSharedProduct", "kind": "executable",
             "buildProfile": "windows-shipping", "applicability": "shared"}
        ]
        findings = check_parity.check_stable_v1_targets([], products)
        self.assertEqual(len(findings), 1)
        self.assertEqual(findings[0].category, "missing-target")
        self.assertEqual(findings[0].severity, "error")
        report = {
            "errorCount": sum(1 for item in findings if item.severity == "error"),
            "warningCount": sum(1 for item in findings if item.severity == "warning"),
        }
        self.assertGreater(report["errorCount"], 0, "a missing shared product must not read as clean")

    def test_shared_only_profile_missing_evidence_still_blocks(self) -> None:
        data = copy.deepcopy(self.data)
        for product in data["profile"]["buildProducts"]:
            product["applicability"] = "shared"
        data["stableV1Products"] = data["profile"]["buildProducts"]
        findings = check_parity.check_configured_targets(data)
        absent = [item for item in findings if item.category == "configured-evidence-absent"]
        self.assertTrue(absent)
        self.assertTrue(
            all(item.severity == "error" for item in absent),
            "absent evidence for an all-shared profile must stay blocking",
        )

    def test_contract_states_the_shared_product_rule(self) -> None:
        readiness = json.loads((REPO_ROOT / "docs" / "site" / "readiness.json").read_text(encoding="utf-8"))
        rules = " ".join(readiness["statusPromotionRules"]).lower()
        self.assertIn("required and shared products are both blocking", rules)


class SchemaContractTests(unittest.TestCase):
    """The inventory shape the checker depends on is itself checked."""

    def test_schema_version_two_is_rejected(self) -> None:
        data = copy.deepcopy(inventory.build_inventory())
        data["schemaVersion"] = 2
        with self.assertRaisesRegex(inventory.InventoryError, "schemaVersion must be 3"):
            check_parity.run_all_checks(data)

    def test_missing_workflow_record_is_rejected(self) -> None:
        data = copy.deepcopy(inventory.build_inventory())
        data.pop("workflow")
        with self.assertRaisesRegex(inventory.InventoryError, "required fields"):
            check_parity.run_all_checks(data)

    def test_truncated_workflow_record_is_rejected(self) -> None:
        data = copy.deepcopy(inventory.build_inventory())
        data["workflow"].pop("buildInvocations")
        with self.assertRaisesRegex(inventory.InventoryError, "workflow record lacks fields"):
            check_parity.run_all_checks(data)

    def test_duplicate_yaml_key_is_rejected(self) -> None:
        with self.assertRaisesRegex(inventory.InventoryError, "duplicate YAML key"):
            workflow_record(
                workflow_document(
                    """
                    lane:
                      steps:
                      - name: One
                        run: cmake -B a -S .
                      steps:
                      - name: Two
                        run: cmake -B b -S .
                    """
                )
            )

    def test_yaml_anchor_is_refused(self) -> None:
        with self.assertRaises(inventory.InventoryError):
            workflow_record(
                "name: x\non:\n  push:\n    branches: [ Working ]\njobs:\n  a:\n    runs-on: &anchor ubuntu-24.04\n"
            )

    def test_oversized_workflow_document_is_refused(self) -> None:
        oversized = "a: 1\n" + "# pad\n" * 900000
        with self.assertRaisesRegex(inventory.workflow_tool.WorkflowError, "byte bound"):
            inventory.workflow_tool.parse_workflow_yaml(oversized)

    def test_deeply_nested_flow_collection_is_refused(self) -> None:
        document = "name: x\non: [push]\njobs:\n  a:\n    runs-on: " + "[" * 40 + "]" * 40 + "\n"
        with self.assertRaisesRegex(inventory.workflow_tool.WorkflowError, "nested deeper"):
            inventory.workflow_tool.parse_workflow_yaml(document)

    def test_duplicate_key_in_a_flow_mapping_is_refused(self) -> None:
        document = "name: x\non: [push]\njobs:\n  a:\n    runs-on: { os: a, os: b }\n"
        with self.assertRaisesRegex(inventory.workflow_tool.WorkflowError, "duplicate YAML key"):
            inventory.workflow_tool.parse_workflow_yaml(document)

    def test_tab_indentation_is_refused(self) -> None:
        with self.assertRaisesRegex(inventory.workflow_tool.WorkflowError, "tab in YAML indentation"):
            inventory.workflow_tool.parse_workflow_yaml("jobs:\n\ta: 1\n")

    def test_cache_reply_entry_bound_is_enforced(self) -> None:
        oversized = {"entries": [{"name": f"SPARK_{index}", "value": "1"} for index in range(5000)]}
        with self.assertRaisesRegex(inventory.InventoryError, "above the"):
            inventory._bound_cache_entries(oversized, "windows-shipping")


class OrchestrationTests(unittest.TestCase):
    """run_all_checks must actually run every check, not merely define it.

    A check that exists but is never called from the orchestrator is the same
    as no check at all, and unit-testing the function directly cannot see that.
    """

    @classmethod
    def setUpClass(cls) -> None:
        cls.data = inventory.build_inventory()

    def categories_for(self, data: dict[str, Any]) -> set[str]:
        return {item.category for item in check_parity.run_all_checks(data)}

    def test_dependent_preset_linkage_runs_in_the_report(self) -> None:
        data = copy.deepcopy(self.data)
        data["cmakePresets"]["buildPresets"].append(
            {"name": "ghost", "configurePreset": "does-not-exist", "hidden": False}
        )
        self.assertIn("dependent-preset-phantom-configure", self.categories_for(data))

    def test_codemodel_provenance_runs_in_the_report(self) -> None:
        data = copy.deepcopy(self.data)
        data["repository"] = {"root": Path(REPO_ROOT).as_posix(), "commit": "b" * 40, "clean": True}
        data["configuredTargetEvidence"] = [
            {
                "profile": "windows-shipping",
                "status": "available",
                "evidenceDirectory": "/somewhere/else",
                "sourceDirectory": "/some/other/checkout",
                "buildDirectory": "/somewhere/else",
                "generator": "Ninja",
                "architecture": "",
                "toolset": "",
                "cacheVariables": {"SPARK_STRICT_DEPS": "OFF"},
                "configurations": ["Debug"],
                "replyDigest": "f" * 64,
                "producerProvenance": {"state": "missing"},
                "targets": [{"target": "TotallyInvented", "kind": "executable", "configuration": "Debug"}],
            }
            if item["profile"] == "windows-shipping"
            else item
            for item in data["configuredTargetEvidence"]
        ]
        categories = self.categories_for(data)
        for expected in (
            "codemodel-source-mismatch",
            "codemodel-build-dir-mismatch",
            "codemodel-generator-mismatch",
            "codemodel-cache-mismatch",
            "codemodel-configuration-missing",
            "codemodel-provenance-missing",
            "configured-target-undeclared",
        ):
            self.assertIn(expected, categories, f"{expected} is defined but never reaches the report")

    def test_live_workflow_semantics_are_clean_in_the_report(self) -> None:
        categories = self.categories_for(copy.deepcopy(self.data))
        self.assertNotIn("workflow-configuration-not-built", categories)
        self.assertNotIn("workflow-shipping-runner-os", categories)

    def test_option_resolution_and_target_resolution_run_in_the_report(self) -> None:
        categories = self.categories_for(copy.deepcopy(self.data))
        self.assertIn("target-name-unresolved", categories)

    def test_report_state_is_derived_from_error_severity_only(self) -> None:
        report = check_parity.build_report(copy.deepcopy(self.data))
        self.assertEqual(report["errorCount"] + report["warningCount"], len(report["findings"]))
        self.assertEqual(report["state"], "blocked" if report["errorCount"] else "clean")

if __name__ == "__main__":
    unittest.main(verbosity=2)
