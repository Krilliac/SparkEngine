#!/usr/bin/env python3
"""Contract tests for fail-closed required workflow execution."""

from __future__ import annotations

import copy
import json
import os
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
import textwrap
import unittest
from unittest import mock
from pathlib import Path

import yaml


REPO_ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO_ROOT / "tools" / "ci"))
import run_controlled_failure_rehearsal as controlled_failure_driver  # noqa: E402
BUILD_WORKFLOW = REPO_ROOT / ".github" / "workflows" / "build.yml"
RELEASE_WORKFLOW = REPO_ROOT / ".github" / "workflows" / "release.yml"
WORKFLOWS_DIR = REPO_ROOT / ".github" / "workflows"
RELEASE_RECOVERY_WORKFLOW = REPO_ROOT / ".github" / "workflows" / "release-recovery.yml"
LOC_COUNTER_WORKFLOW = REPO_ROOT / ".github" / "workflows" / "loc-counter.yml"
SITE_DATA_PUBLISH_WORKFLOW = REPO_ROOT / ".github" / "workflows" / "site-data-publish.yml"
TRUSTED_CI_AGGREGATE_WORKFLOW = REPO_ROOT / ".github" / "workflows" / "trusted-ci-aggregate.yml"
CHECK_FORMAT_SCRIPT = REPO_ROOT / ".github" / "scripts" / "check-format-changed.sh"
CHECK_FORMAT_COMMAND = "bash .github/scripts/check-format-changed.sh"
CHECK_FORMAT_TEST_COMMAND = "bash .github/scripts/test-check-format-changed.sh"
README = REPO_ROOT / "README.md"
TEST_COUNT_RATCHET = REPO_ROOT / ".github" / "test-count-ratchet.json"
CMAKE_ROOT = REPO_ROOT / "CMakeLists.txt"
BUILD_IMGUI_CMAKE = REPO_ROOT / "cmake" / "BuildImGui.cmake"
TEMPLATE_VERIFIER = REPO_ROOT / "cmake" / "VerifyInstalledTemplates.cmake"
TEMPLATE_RUNTIME_HEADER = REPO_ROOT / "SparkEngine" / "Source" / "Game" / "TemplateRuntime.h"
FPS_TEMPLATE_HEADER = REPO_ROOT / "Templates" / "FPSStarter" / "Source" / "GameModule.h"
TESTS_CMAKE = REPO_ROOT / "Tests" / "CMakeLists.txt"
TEST_TELEMETRY_SPOOL = REPO_ROOT / "Tests" / "TestTelemetrySpool.cpp"
TELEMETRY_EXPECTED_COUNT = 10
REQUIRED_CI_JOBS = (
    "fuzz-policy",
    "validate-ci-tools",
    "performance-budget-governance",
    "check-format",
    "validate-prompts",
    "validate-ops100",
    "secret-scan",
    "check-thirdparty-manifest",
    "check-supply-chain",
    "dependency-policy",
    "license-compliance",
    "build-linux-asan",
    "build-linux-tsan",
    "security-runtime",
    "build-windows-vs2022",
    "module-profile-lifecycle",
    "build-windows-shipping",
    "module-profile-package-smoke",
    "build-linux-gcc",
    "build-linux-clang",
    "coverage",
    "clang-tidy",
    "analysis-regressions",
    "todo-count",
    "build-installer",
    "aggregate-test-stats",
    "module-evidence",
    "network-security",
    "docs-health",
    "site-data-full-determinism",
)
REQUIRED_CI_JOBS_JSON = json.dumps(REQUIRED_CI_JOBS, separators=(",", ":"))
MINGW_WINE_JOB = "build-linux-mingw-wine"

# Every check tools/validate-all.sh runs must make CI red when it fails. Each
# maps to the required job and the exact run line that invokes it (or its
# direct equivalent: the .sh wrapper's exec target, or the CMake target that
# runs the same checker). A check may instead be advisory only with a reason.
VALIDATE_ALL = REPO_ROOT / "tools" / "validate-all.sh"
VALIDATE_ALL_REQUIRED_INVOCATIONS = {
    "check-pragma-once.sh": ("validate-ci-tools", "bash tools/check-pragma-once.sh"),
    "check-editor-panels.sh": ("validate-ci-tools", "bash tools/check-editor-panels.sh"),
    "check-test-registration.sh": ("validate-ci-tools", "bash tools/check-test-registration.sh"),
    "check-deprecated-submodules.sh": ("validate-ci-tools", "bash tools/check-deprecated-submodules.sh"),
    "check-thirdparty-manifest-sync.sh": (
        "check-thirdparty-manifest",
        "./tools/check-thirdparty-manifest-sync.sh --ci",
    ),
    # check-supply-chain.sh only execs this checker.
    "check-supply-chain.sh": ("check-supply-chain", "python3 tools/check-supply-chain.py"),
    # cmake/SparkFuzzPolicy.cmake runs check_fuzz_policy.py --ci, as the .sh does.
    "check-fuzz-policy.sh": (
        "fuzz-policy",
        "cmake --build build/fuzz-policy --target check-fuzz-policy",
    ),
    "check-wiki-nav.sh": ("validate-ci-tools", "bash tools/check-wiki-nav.sh"),
    "check-wiring.sh": ("validate-ci-tools", "bash tools/check-wiring.sh"),
    "check-doxygen-coverage.sh": ("validate-ci-tools", "bash tools/check-doxygen-coverage.sh check"),
    "check-cross-utilization.sh": ("validate-ci-tools", "bash tools/check-cross-utilization.sh"),
    "check-di-singletons.sh": ("validate-ci-tools", "bash tools/check-di-singletons.sh"),
    "check-module-asset-refs.py": ("validate-ci-tools", "python3 tools/check-module-asset-refs.py"),
    # The non-gated .sh runs this declarative validation plus the adversarial
    # unit tests, which validate-ci-tools also runs as its own step.
    "check-module-evidence.sh": (
        "validate-ci-tools",
        "python3 tools/module-evidence/validate_manifest.py --manifest tools/module-evidence/manifest.json"
        " --repo-root . --policy-only",
    ),
}
VALIDATE_ALL_ADVISORY_CHECKS = {
    "check-bloat.sh": "size thresholds are guidance (CLAUDE.md); new-only mode is red on files awaiting review",
    "check-wiki-quality.sh": "validate-all runs it with --warn-only by design",
}

CLANG_TIDY_SOURCE_ROOTS = (
    "SparkEngine/Source",
    "SparkEditor/Source",
    "SparkConsole/src",
    "SparkDaemon/src",
    "SparkGateway/src",
    "SparkLauncher/src",
    "SparkServer/src",
    "SparkWorker/src",
    "SparkCooker/src",
    "SparkAutomation/src",
    "SparkBuild/src",
    "SparkInstaller/src",
    "SparkShaderCompiler/src",
    "SparkAssetPipelineCore/src",
    "SparkCrashReporter/src",
    "GameModules",
)

# Every failure suppression (``|| true``, ``|| :``, ``|| echo``, ``|| exit 0``)
# inside a required job, keyed by exact (job, step, stripped run line). Only
# cache statistics, cache hygiene, fallback selection, and failure-only
# reporting lines belong here. A suppression on a line that produces gate
# evidence (a scan, test, count, or validator) must be fixed, never listed.
REVIEWED_REQUIRED_JOB_SUPPRESSIONS = frozenset({
    ("check-format", "Extract check-format error summary", "check-format-output.log || true"),
    ("build-linux-asan", "Configure CMake (ASan + UBSan + LSan)", 'command -v ccache >/dev/null && ccache --zero-stats || echo "::warning::ccache not installed, proceeding without cache"'),
    ("build-linux-asan", "Print ccache stats", 'command -v ccache >/dev/null && ccache --show-stats || echo "::warning::ccache not installed, skipping stats"'),
    ("build-linux-tsan", "Configure CMake (TSan)", 'command -v ccache >/dev/null && ccache --zero-stats || echo "::warning::ccache not installed, proceeding without cache"'),
    ("build-linux-tsan", "Print ccache stats", 'command -v ccache >/dev/null && ccache --show-stats || echo "::warning::ccache not installed, skipping stats"'),
    ("build-windows-vs2022", "Print sccache stats", 'sccache --show-stats 2>&1 | tee sccache-stats.txt || echo "::warning::sccache --show-stats failed"'),
    ("build-windows-vs2022", "Print sccache stats", 'sccache --stop-server || echo "::warning::sccache --stop-server failed"'),
    ("build-linux-gcc", "Configure CMake", 'command -v ccache >/dev/null && ccache --zero-stats || echo "::warning::ccache not installed, proceeding without cache"'),
    ("build-linux-gcc", "Build all targets", "find build -name '*.pch' -delete 2>/dev/null || true"),
    ("build-linux-gcc", "Print ccache stats", 'command -v ccache >/dev/null && ccache --show-stats || echo "::warning::ccache not installed, skipping stats"'),
    ("build-linux-clang", "Configure CMake", 'command -v ccache >/dev/null && ccache --zero-stats || echo "::warning::ccache not installed, proceeding without cache"'),
    ("build-linux-clang", "Build all targets", "find build -name '*.pch' -delete 2>/dev/null || true"),
    ("build-linux-clang", "Build all targets", "find build -name 'lib*.a' -delete 2>/dev/null || true"),
    ("build-linux-clang", "Print ccache stats", 'command -v ccache >/dev/null && ccache --show-stats || echo "::warning::ccache not installed, skipping stats"'),
    ("coverage", "Configure", 'command -v ccache >/dev/null && ccache --zero-stats || echo "::warning::ccache not installed, proceeding without cache"'),
    ("coverage", "Print ccache stats", 'command -v ccache >/dev/null && ccache --show-stats || echo "::warning::ccache not installed, skipping stats"'),
    ("clang-tidy", "Run clang-tidy", "warn_count=$(grep -cE ':\\s*(warning|error):' clang-tidy-output.log || true)"),
    ("clang-tidy", "Extract clang-tidy error summary", "clang-tidy-output.log || true"),
})
FAILURE_SUPPRESSION = re.compile(r"\|\|\s*(?:true\b|:(?=\s|$|\))|echo\b|exit\s+0\b)")

# C/C++ suffixes check-format must route to clang-format. Objective-C++
# (.mm) is Metal-only platform code and is deliberately outside the gate.
FORMAT_ROOTS = (
    "SparkEngine/Source", "GameModules", "SparkEditor/Source", "SparkConsole/src",
    "SparkShaderCompiler/src", "SparkBuild/src", "SparkInstaller/src", "SparkDaemon/src",
    "SparkServer/src", "SparkGateway/src", "SparkCooker/src", "SparkWorker/src",
    "SparkAutomation/src", "SparkLauncher/src", "SparkUI", "Tests", "FuzzerTests",
)
CXX_SOURCE_SUFFIXES = frozenset({".h", ".hh", ".hpp", ".hxx", ".inl", ".ipp", ".c", ".cc", ".cpp", ".cxx"})

sys.path.insert(0, str(REPO_ROOT / "Tools"))

from buildmatrix.workflow import WorkflowError, parse_workflow_yaml  # noqa: E402
from validate_ctest_policy import parse_cmake  # noqa: E402


def bash_executable() -> str:
    """Resolve Bash for release-workflow fixtures on GitHub and Windows hosts."""

    if os.name == "nt":
        # ``bash`` on PATH can be the WindowsApps WSL launcher. Its cwd and
        # environment forwarding differ from the Windows Git Bash shell used
        # by the release workflow, so prefer the actual Git installation.
        git_bash = Path(os.environ.get("ProgramFiles", r"C:\Program Files")) / "Git" / "bin" / "bash.exe"
        if git_bash.is_file():
            return str(git_bash)
    found = shutil.which("bash")
    if found:
        if os.name == "nt" and any(part.casefold() == "windowsapps" for part in Path(found).parts):
            raise FileNotFoundError(
                "Git Bash is required for release-workflow fixtures; the WindowsApps WSL launcher is incompatible"
            )
        return found
    common = Path(os.environ.get("ProgramFiles", r"C:\Program Files")) / "Git" / "bin" / "bash.exe"
    if common.is_file():
        return str(common)
    raise FileNotFoundError("bash is required for release-workflow fixture execution")


RELEASE_TAG_HELPERS = ("stable_release_tag.py", "nightly_release_tag.py")


def local_release_fixture_script(script: str, root: Path) -> str:
    """Run the metadata step against ``root`` with the real release tag helpers.

    The helpers are copied into the fixture tree at the path release.yml invokes,
    and the Ubuntu-only ``python3`` command is bound to the test interpreter.
    """

    helper_dir = root / ".github" / "scripts"
    helper_dir.mkdir(parents=True, exist_ok=True)
    for helper in RELEASE_TAG_HELPERS:
        shutil.copyfile(REPO_ROOT / ".github" / "scripts" / helper, helper_dir / helper)
    invocations = re.findall(r"\bpython3 \.github/scripts/(\S+)", script)
    if sorted(set(invocations)) != sorted(RELEASE_TAG_HELPERS):
        raise AssertionError(f"release metadata must invoke exactly the tag helpers; found {invocations}")
    if "python3 -" in script or "<<" in script:
        raise AssertionError("release metadata must not embed an inline tag contract")
    interpreter = shlex.quote(Path(sys.executable).as_posix())
    return script.replace("python3 .github/scripts/", f"{interpreter} .github/scripts/")


def step_blocks(workflow: str) -> list[tuple[str, str]]:
    """Return named YAML step blocks at any job indentation depth."""

    lines = workflow.splitlines()
    starts: list[tuple[int, int, str]] = []
    for index, line in enumerate(lines):
        match = re.match(r"^(?P<indent> +)-\s+name:\s*(?P<name>.*)$", line)
        if match:
            starts.append((index, len(match.group("indent")), match.group("name")))

    blocks: list[tuple[str, str]] = []
    for start, indent, raw_name in starts:
        end = len(lines)
        for candidate in range(start + 1, len(lines)):
            line = lines[candidate]
            if not line.strip():
                continue
            candidate_indent = len(line) - len(line.lstrip(" "))
            if candidate_indent < indent:
                end = candidate
                break
            if candidate_indent == indent and re.match(r"^\s*-\s+", line):
                end = candidate
                break
        name = raw_name.strip().strip('"')
        blocks.append((name, "\n".join(lines[start:end])))
    return blocks


def status_is_enforced(block: str, variable: str) -> bool:
    """Return whether a captured producer status ultimately controls an exit."""

    reference = rf'\$(?:\{{{re.escape(variable)}\}}|{re.escape(variable)}\b)'
    if re.search(rf'(?m)^\s*exit\s+["\']?{reference}["\']?\s*$', block):
        return True

    for match in re.finditer(r"(?ms)^\s*if\s+(?P<condition>[^\n]+)\n(?P<body>.*?)^\s*fi\s*$", block):
        if re.search(reference, match.group("condition")) and re.search(
            r"(?m)^\s*exit\s+(?:[1-9][0-9]*|[^\n]*\$)", match.group("body")
        ):
            return True
    return False


def has_explicit_pipeline_status(block: str) -> bool:
    """Return whether every substantive tee pipeline has enforced status."""

    lines = block.splitlines()
    tee_indices = [
        index
        for index, line in enumerate(lines)
        if re.search(r"\|\s*tee\b", line)
        and not re.match(r"^\s*(?:echo|printf)\b", line)
    ]
    captured_variables: list[str] = []
    for tee_index in tee_indices:
        capture_match = None
        for candidate in lines[tee_index + 1 :]:
            if not candidate.strip() or candidate.lstrip().startswith("#"):
                continue
            capture_match = re.match(
                r"^\s*([A-Za-z_][A-Za-z0-9_]*)=\$\{PIPESTATUS\[0\]\}\s*$",
                candidate,
            )
            break
        if capture_match is None:
            return False
        captured_variables.append(capture_match.group(1))

    return bool(tee_indices) and all(
        status_is_enforced(block, variable) for variable in captured_variables
    )


def pipefail_precedes_every_pipeline(block: str) -> bool:
    """Track active pipefail state and require it before each tee pipeline."""

    pipefail_active = False
    saw_pipeline = False
    for line in block.splitlines():
        stripped = line.strip()
        if not stripped or stripped.startswith("#"):
            continue
        if re.match(r"^set\s+\+[a-z]*o\s+pipefail\b", stripped):
            pipefail_active = False
            continue
        if re.match(r"^set\s+-[a-z]*o\s+pipefail\b", stripped):
            pipefail_active = True
            continue
        if re.search(r"\|\s*tee\b", line) and not re.match(
            r"^\s*(?:echo|printf)\b", line
        ):
            saw_pipeline = True
            if not pipefail_active:
                return False
    return saw_pipeline


def unprotected_tee_steps(workflow: str) -> list[str]:
    """Find steps whose producer status can be hidden by ``tee``."""

    failures: list[str] = []
    for name, block in step_blocks(workflow):
        if re.search(r"\|\s*tee\b", block) is None:
            continue
        captures_pipeline_status = "PIPESTATUS[0]" in block
        if captures_pipeline_status and has_explicit_pipeline_status(block):
            continue
        if not captures_pipeline_status and pipefail_precedes_every_pipeline(block):
            continue
        failures.append(name)
    return failures


def named_step(workflow: str, name: str) -> str:
    matches = [block for step_name, block in step_blocks(workflow) if step_name == name]
    if len(matches) != 1:
        raise AssertionError(f"expected exactly one workflow step named {name!r}, found {len(matches)}")
    return matches[0]


def aggregate_failure_terminalization_errors(workflow: str) -> list[str]:
    """Require authenticated failure publication before the aggregate action fails."""

    try:
        finalize = named_step(workflow, "Finalize exact aggregate status")
    except AssertionError as error:
        return [str(error)]

    failure_start = finalize.find("if (state !== 'success') {")
    failure_end = finalize.find("\n          const exactEvidence", failure_start)
    if failure_start < 0 or failure_end < 0:
        return ["aggregate failure branch is missing or unbounded"]
    failure = finalize[failure_start:failure_end]
    required = {
        "pending identity validation": "statusContract.validateLatestPendingStatus({",
        "authenticated failure publication": "state: 'failure'",
        "failure description": "failureDescription,",
        "post-publication combined inventory": "getCombinedStatusForRef({",
        "post-publication listed inventory": "listCommitStatusesForRef({",
        "exact published failure id": "postFailureMatches[0].id !== publishedFailure.id",
        "exact published failure state": "postFailureMatches[0].state !== 'failure'",
        "listed failure state": "postFailureListed.state !== 'failure'",
        "authenticated bot login": "postFailureListed.creator?.login !== 'github-actions[bot]'",
        "authenticated bot id": "postFailureListed.creator?.id !== 41898282",
        "post-publication rejection": "Post-publication aggregate failure identity changed.",
        "action failure": "core.setFailed(`Trusted exact-source aggregate status failed:",
    }
    errors = [label for label, marker in required.items() if failure.count(marker) != 1]
    if errors:
        return errors

    ordered = [
        "statusContract.validateLatestPendingStatus({",
        "const publishedFailure = await statusContract.publishValidatedTerminalStatus({",
        "const [postFailureCombined, postFailureListedResponse] = await Promise.all([",
        "Post-publication aggregate failure identity changed.",
        "core.setFailed(`Trusted exact-source aggregate status failed:",
    ]
    positions = [failure.index(marker) for marker in ordered]
    if positions != sorted(positions) or len(set(positions)) != len(positions):
        errors.append("aggregate failure publication is not authenticated and verified before failure")
    return errors


def yaml_section(workflow: str, key: str, *, indent: int) -> str:
    """Return one mapping entry using indentation, rejecting duplicate keys."""

    lines = workflow.splitlines()
    pattern = re.compile(rf"^{' ' * indent}{re.escape(key)}:\s*(?:#.*)?$")
    starts = [index for index, line in enumerate(lines) if pattern.match(line)]
    if len(starts) != 1:
        raise AssertionError(f"expected exactly one YAML mapping {key!r} at indent {indent}")
    start = starts[0]
    end = len(lines)
    for index in range(start + 1, len(lines)):
        line = lines[index]
        if not line.strip() or line.lstrip().startswith("#"):
            continue
        candidate_indent = len(line) - len(line.lstrip(" "))
        if candidate_indent <= indent:
            end = index
            break
    return "\n".join(lines[start:end])


def run_command(block: str, *, indent: int = 4) -> str | None:
    """Return a step's ``run:`` command folded back into a single line.

    A folded (``>-``) scalar is the same command as an inline one, but a literal
    comparison cannot see that: when the readiness gate grew a second flag and
    moved to ``run: >-``, every exact check of it silently started comparing
    against the string ``>-`` instead of against the command. Folding here keeps
    the comparison exact without pinning the YAML style the command is written
    in. Returns None when the step does not carry exactly one ``run:``.
    """

    pattern = re.compile(rf"^{' ' * indent}run:[ \t]*(.*?)[ \t]*$", re.MULTILINE)
    matches = list(pattern.finditer(block))
    if len(matches) != 1:
        return None
    head = matches[0].group(1)
    if head not in {">", ">-", ">+", "|", "|-", "|+"}:
        return head
    folded: list[str] = []
    for line in block[matches[0].end():].split("\n")[1:]:
        if not line.strip():
            break
        if len(line) - len(line.lstrip(" ")) <= indent:
            break
        folded.append(line.strip())
    return " ".join(folded)


def suppress_run_command(step: str) -> str:
    """Append a failure-swallowing suffix to the step's command, whatever its style."""

    lines = step.rstrip("\n").split("\n")
    lines[-1] = f"{lines[-1]} || echo ignored"
    return "\n".join(lines) + step[len(step.rstrip("\n")):]


def inject_before_run(step: str, injected: str) -> str:
    """Insert a sibling key immediately above the step's ``run:`` key."""

    lines = step.split("\n")
    for index, line in enumerate(lines):
        if line.strip().startswith("run:"):
            lines.insert(index, injected)
            break
    else:
        raise AssertionError("step has no run: key to inject above")
    return "\n".join(lines)


def exact_field(block: str, field: str, value: str, *, indent: int = 4) -> bool:
    pattern = re.compile(
        rf"^{' ' * indent}{re.escape(field)}:\s*(.*?)\s*(?:#.*)?$",
        re.MULTILINE,
    )
    matches = pattern.findall(block)
    return len(matches) == 1 and matches[0] == value


def telemetry_ctest_contract_errors(cmake: str) -> list[str]:
    """Validate the exact executable selector behind the required telemetry job."""

    errors: list[str] = []
    marker = "add_test(NAME TelemetrySpool"
    if cmake.count(marker) != 1:
        return ["Tests/CMakeLists.txt must register TelemetrySpool exactly once"]

    start = cmake.index(marker)
    end = cmake.find("\nadd_test(", start + len(marker))
    if end == -1:
        end = len(cmake)
    block = cmake[start:end]

    expected_command = "add_test(NAME TelemetrySpool COMMAND $<TARGET_FILE:SparkTests> --warn-is-error)"
    expected_environment = (
        'ENVIRONMENT "SPARK_TEST_NAME=Telemetry_SpoolRecovery;'
        f'SPARK_TEST_EXPECT_COUNT={TELEMETRY_EXPECTED_COUNT}"'
    )
    for fragment in (expected_command, expected_environment, 'LABELS "telemetry-integration"', "TIMEOUT 30"):
        if block.count(fragment) != 1:
            errors.append(f"TelemetrySpool CTest is missing/duplicating {fragment}")
    if "--quiet" in block:
        errors.append("TelemetrySpool CTest must not suppress selected-test evidence")
    if cmake.count("TestTelemetrySpool.cpp") != 1:
        errors.append("SparkTests must compile TestTelemetrySpool.cpp exactly once")
    return errors


def versioned_publication_gate_errors(workflow: str) -> list[str]:
    """Validate the exact fail-closed gate before versioned publication.

    The parsed-YAML contract runs first and unconditionally: the text matcher
    below reads the file line by line, so a step it cannot find (a flow-mapping
    step) or a decoy copy it finds instead (text inside a block scalar) must not
    cut the structural check short.
    """

    errors = profile_required_gates_job_errors(workflow)
    try:
        readiness = named_step(workflow, PROFILE_GATES_READINESS_STEP)
    except AssertionError as error:
        return errors + [str(error)]

    if not exact_field(
        readiness,
        "if",
        "needs.prepare.outputs.is_versioned == 'true'",
        indent=6,
    ):
        errors.append("stable-v1 publication gate must use the exact versioned-release condition")
    if run_command(readiness, indent=6) != " ".join(PROFILE_GATES_READINESS_RUN):
        errors.append("stable-v1 publication gate must run the exact stage-specific readiness validators")
    if not exact_field(readiness, "shell", "bash", indent=6):
        errors.append("stable-v1 publication gate must use the exact bash shell contract")
    if re.search(
        r'''(?mx)^\s+(?:continue-on-error|'continue-on-error'|"continue-on-error")\s*:''',
        readiness,
    ):
        errors.append("stable-v1 publication gate must not continue on error")
    return errors


class UniqueKeyLoader(yaml.SafeLoader):
    """SafeLoader that rejects duplicate mapping keys.

    PyYAML silently keeps the last of two equal keys, so a second ``needs:`` or
    ``if:`` would let a structural check read one value while a reviewer reads
    the other. A duplicate is refused instead of resolved.
    """


def _construct_unique_mapping(loader: yaml.SafeLoader, node: yaml.MappingNode, deep: bool = False) -> dict:
    loader.flatten_mapping(node)
    seen: set[object] = set()
    for key_node, _value_node in node.value:
        key = loader.construct_object(key_node, deep=deep)
        if key in seen:
            raise yaml.constructor.ConstructorError(
                None, None, f"duplicate mapping key {key!r}", key_node.start_mark
            )
        seen.add(key)
    return loader.construct_mapping(node, deep=deep)


UniqueKeyLoader.add_constructor(yaml.resolver.BaseResolver.DEFAULT_MAPPING_TAG, _construct_unique_mapping)


def job_needs(job: dict) -> list[object]:
    """Return a job's ``needs`` as a list, whichever YAML form declares it."""

    needs = job.get("needs", [])
    return list(needs) if isinstance(needs, list) else [needs]


def yaml_strings(value: object) -> list[str]:
    """Return every string scalar nested anywhere inside a parsed YAML value."""

    if isinstance(value, str):
        return [value]
    if isinstance(value, dict):
        return [text for item in value.values() for text in yaml_strings(item)]
    if isinstance(value, list):
        return [text for item in value for text in yaml_strings(item)]
    return []


def normalized_run_lines(run: object) -> list[str] | None:
    """Return a ``run:`` script as whitespace-normalized logical lines.

    Line continuations and indentation are presentation; every token that can
    change the exit status (``|| true``, ``|| :``, ``; exit 0``, ``set +e``)
    survives normalization, so an exact comparison still fails closed.
    """

    if not isinstance(run, str):
        return None
    return [" ".join(line.split()) for line in run.replace("\\\n", " ").splitlines() if line.strip()]


def asan_configure_errors(document: dict) -> list[str]:
    """Keep Debug optimization explicit without losing sanitizer instrumentation."""

    steps = document.get("jobs", {}).get("build-linux-asan", {}).get("steps", [])
    configure = [step for step in steps if step.get("name") == "Configure CMake (ASan + UBSan + LSan)"]
    if len(configure) != 1:
        return ["ASan must have exactly one configure step"]
    commands = normalized_run_lines(configure[0].get("run")) or []
    cmake = [command for command in commands if command.startswith("cmake ")]
    if len(cmake) != 1:
        return ["ASan must have exactly one CMake configure command"]
    try:
        argv = shlex.split(cmake[0])
    except ValueError as error:
        return [f"ASan configure arguments are invalid: {error}"]
    definitions: dict[str, list[str]] = {}
    for argument in argv:
        match = re.fullmatch(r"-D([^:=]+)(?::[^=]+)?=(.*)", argument)
        if match:
            definitions.setdefault(match[1], []).append(match[2])
    instrumentation = "-fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer"
    expected = {
        "CMAKE_BUILD_TYPE": "Debug",
        "BUILD_TESTS": "ON",
        "SPARK_LIFECYCLE_TEST_HOOKS": "ON",
        "CMAKE_CXX_FLAGS_DEBUG": "-g -Og",
        "CMAKE_C_FLAGS_DEBUG": "-g -Og",
        "CMAKE_CXX_FLAGS": instrumentation,
        "CMAKE_C_FLAGS": instrumentation,
        "CMAKE_EXE_LINKER_FLAGS": "-fsanitize=address,undefined -no-pie",
        "CMAKE_SHARED_LINKER_FLAGS": "-fsanitize=address,undefined",
    }
    return [f"ASan configure must define {name}={value!r} exactly once"
            for name, value in expected.items() if definitions.get(name) != [value]]


PROFILE_GATES_JOB = "profile-required-gates"
PROFILE_GATES_CHECKOUT_STEP = "Checkout exact candidate source"
PROFILE_GATES_REQUIRED_CI_STEP = "Verify candidate commit passed Required CI Gate"
PROFILE_GATES_READINESS_STEP = "Verify stable-v1 candidate is qualified for versioned publication"
PROFILE_GATES_FUZZ_STEP = "Verify SEC-120 parser fuzz-policy closure"
PROFILE_GATES_QUALIFY_STEP = "Qualify candidate and record the release qualification report"
PROFILE_GATES_REPORT_STEP = "Retain the release qualification report"
PROFILE_GATES_QUALIFY_RUN = (
    'if [[ "${NEEDS_PREPARE_OUTPUTS_VERSION}" == "0.9.0" ]]; then',
    "stage=predecessor",
    "else",
    "stage=stable-v1",
    "fi",
    'python3 tools/release_qualification.py --stage "$stage" --candidate-sha "$CANDIDATE_SHA" '
    '--exact-ci "$RUNNER_TEMP/profile-required-gates-exact-ci.out" '
    '--output "$RUNNER_TEMP/release-qualification.json"',
)
# The v0.9 bootstrap and ordinary v1 qualification are distinct stages. Pin both
# exact validators and the version branch so neither path can be weakened by a
# waiver, a swapped selector, or a successful no-op.
PROFILE_GATES_READINESS_RUN = (
    'if [[ "${NEEDS_PREPARE_OUTPUTS_VERSION}" == "0.9.0" ]]; then',
    "python3 tools/site-data/validate.py --require-predecessor-candidate",
    "else",
    "python3 tools/site-data/validate.py --require-candidate-ready",
    "fi",
)
# Workflow-level env and defaults reach every step of the gates job just as the
# job-level keys it may not declare would: env: BASH_ENV sources a candidate file
# before each bash step, and defaults.run can re-root or re-shell every run.
# PyYAML (YAML 1.1) loads a bare `on:` key as boolean True, a quoted one as "on".
PROFILE_GATES_WORKFLOW_KEYS = frozenset({"name", "run-name", "on", True, "permissions", "concurrency", "jobs"})
# Every other job key -- if, continue-on-error, environment, strategy, uses,
# secrets, env, concurrency -- could skip, tolerate, re-route, or arm the job,
# so the gates job is held to an allowlist rather than a list of known bypasses.
PROFILE_GATES_JOB_KEYS = frozenset({"needs", "runs-on", "timeout-minutes", "permissions", "steps"})
PROFILE_GATES_READ_ONLY_SCOPES = frozenset({"read", "none"})


def profile_required_gates_job_errors(workflow: str) -> list[str]:
    """REL-190: candidate gating is a named job the release job cannot bypass.

    The exact Required CI Gate check, the stage-specific readiness validator and
    the SEC-120 fuzz closure run in ``profile-required-gates``. ``release`` (the
    environment-protected publisher) must need that job and must carry no
    job-level ``if``: GitHub skips a job whose dependency failed only through the
    implicit ``success()`` condition, and ``always()`` or ``!cancelled()``
    replaces it. The gates job itself may not be skipped, tolerated, suppressed
    or granted publication authority. The workflow is parsed as YAML so quoting,
    flow mappings, ``permissions: write-all`` and duplicate keys cannot hide a
    bypass from a line-oriented match.
    """

    try:
        document = yaml.load(workflow, Loader=UniqueKeyLoader)
    except yaml.YAMLError as error:
        return [f"release workflow is not valid YAML: {error}"]
    jobs = document.get("jobs") if isinstance(document, dict) else None
    if not isinstance(jobs, dict):
        return ["release workflow has no jobs mapping"]
    gates = jobs.get(PROFILE_GATES_JOB)
    release = jobs.get("release")
    if not isinstance(gates, dict) or not isinstance(release, dict):
        return ["release workflow must define both profile-required-gates and release jobs"]

    errors: list[str] = []
    unexpected_workflow_keys = sorted(str(key) for key in document if key not in PROFILE_GATES_WORKFLOW_KEYS)
    if unexpected_workflow_keys:
        errors.append(
            f"release workflow declares workflow-level keys {unexpected_workflow_keys} "
            "that reach every profile-required-gates step"
        )
    for job_id, job in jobs.items():
        if not isinstance(job, dict):
            errors.append(f"job {job_id} is not a mapping")
            continue
        for needed in job_needs(job):
            if needed not in jobs:
                errors.append(f"job {job_id} needs unknown job {needed!r}")

    if PROFILE_GATES_JOB not in job_needs(release):
        errors.append("release job must need profile-required-gates")
    if "if" in release:
        errors.append(
            "release job must not declare a job-level if: a status function such as always() "
            "would run it after profile-required-gates failed"
        )

    unexpected_keys = sorted(str(key) for key in gates if key not in PROFILE_GATES_JOB_KEYS)
    if unexpected_keys:
        errors.append(f"profile-required-gates declares disallowed job-level keys {unexpected_keys}")
    if job_needs(gates) != ["prepare"]:
        errors.append("profile-required-gates must need exactly [prepare]")
    permissions = gates.get("permissions")
    if not isinstance(permissions, dict) or any(
        scope not in PROFILE_GATES_READ_ONLY_SCOPES for scope in permissions.values()
    ):
        errors.append("profile-required-gates permissions must be an explicit read-only mapping")
    prepare = jobs.get("prepare")
    prepare_outputs = prepare.get("outputs") if isinstance(prepare, dict) else None
    for text in yaml_strings(gates):
        if re.search(r"\bsecrets\s*[.\[]", text):
            errors.append("profile-required-gates must not reference a secret")
        for needed, output in re.findall(r"\bneeds\.([A-Za-z0-9_-]+)\.outputs\.([A-Za-z0-9_-]+)", text):
            if needed != "prepare" or not isinstance(prepare_outputs, dict) or output not in prepare_outputs:
                errors.append(f"profile-required-gates references undeclared needs.{needed}.outputs.{output}")

    steps = gates.get("steps")
    if not isinstance(steps, list) or not all(isinstance(step, dict) for step in steps):
        return errors + ["profile-required-gates steps must be a list of mappings"]
    expected_order = [
        PROFILE_GATES_CHECKOUT_STEP,
        PROFILE_GATES_REQUIRED_CI_STEP,
        PROFILE_GATES_READINESS_STEP,
        PROFILE_GATES_FUZZ_STEP,
        PROFILE_GATES_QUALIFY_STEP,
        PROFILE_GATES_REPORT_STEP,
    ]
    if [step.get("name") for step in steps] != expected_order:
        errors.append(f"profile-required-gates must run exactly the steps {expected_order} in order")
    by_name = {step.get("name"): step for step in steps}

    checkout = by_name.get(PROFILE_GATES_CHECKOUT_STEP, {})
    if (
        set(checkout) != {"name", "uses", "with"}
        or not str(checkout.get("uses", "")).startswith("actions/checkout@")
        or checkout.get("with") != {"ref": "${{ github.sha }}", "persist-credentials": False}
    ):
        errors.append("profile-required-gates must check out the exact candidate commit without credentials")

    required_ci = by_name.get(PROFILE_GATES_REQUIRED_CI_STEP, {})
    if (
        set(required_ci) != {"name", "env", "run"}
        or required_ci.get("env") != {"GH_TOKEN": "${{ github.token }}", "TARGET_SHA": "${{ github.sha }}"}
        or normalized_run_lines(required_ci.get("run")) != [
            "set -euo pipefail",
            'GITHUB_OUTPUT="$RUNNER_TEMP/profile-required-gates-exact-ci.out" '
            "python3 .github/scripts/verify-exact-required-gate.py",
        ]
    ):
        errors.append("profile-required-gates Required CI check must be the exact unconditional fail-closed verifier")

    readiness = by_name.get(PROFILE_GATES_READINESS_STEP, {})
    if (
        set(readiness) != {"name", "if", "shell", "env", "run"}
        or readiness.get("if") != "needs.prepare.outputs.is_versioned == 'true'"
        or readiness.get("shell") != "bash"
        or readiness.get("env") != {"NEEDS_PREPARE_OUTPUTS_VERSION": "${{ needs.prepare.outputs.version }}"}
        or normalized_run_lines(readiness.get("run")) != list(PROFILE_GATES_READINESS_RUN)
    ):
        errors.append("profile-required-gates readiness gate must be the exact versioned-only bash step")

    fuzz = by_name.get(PROFILE_GATES_FUZZ_STEP, {})
    if set(fuzz) != {"name", "run"} or normalized_run_lines(fuzz.get("run")) != [
        "python3 tools/fuzz-policy/check_fuzz_policy.py --source-root . --ci --require-closure"
    ]:
        errors.append("profile-required-gates must run the unconditional SEC-120 closure check")

    qualify = by_name.get(PROFILE_GATES_QUALIFY_STEP, {})
    if (
        set(qualify) != {"name", "if", "shell", "env", "run"}
        or qualify.get("if") != "${{ !cancelled() && needs.prepare.outputs.is_versioned == 'true' }}"
        or qualify.get("shell") != "bash"
        or qualify.get("env") != {
            "CANDIDATE_SHA": "${{ github.sha }}",
            "NEEDS_PREPARE_OUTPUTS_VERSION": "${{ needs.prepare.outputs.version }}",
        }
        or normalized_run_lines(qualify.get("run")) != list(PROFILE_GATES_QUALIFY_RUN)
    ):
        errors.append("profile-required-gates must run the exact versioned-only release qualification step")

    report = by_name.get(PROFILE_GATES_REPORT_STEP, {})
    report_with = report.get("with")
    if (
        set(report) != {"name", "if", "uses", "with"}
        or report.get("if") != "${{ always() && needs.prepare.outputs.is_versioned == 'true' }}"
        or not str(report.get("uses", "")).startswith("actions/upload-artifact@")
        or not isinstance(report_with, dict)
        or report_with.get("path") != "${{ runner.temp }}/release-qualification.json"
        or not isinstance(report_with.get("retention-days"), int)
        or report_with["retention-days"] < 90
    ):
        errors.append("profile-required-gates must retain the release qualification report for 90 days")

    release_steps = release.get("steps")
    release_step_names = {
        step.get("name") for step in release_steps if isinstance(step, dict)
    } if isinstance(release_steps, list) else set()
    for moved in (PROFILE_GATES_READINESS_STEP, PROFILE_GATES_FUZZ_STEP):
        if moved in release_step_names:
            errors.append(f"{moved!r} belongs to profile-required-gates, not release")
    return errors


def release_acceptance_gate_errors(workflow: str) -> list[str]:
    """Require both final publication paths to use the fail-closed acceptance gate."""

    errors: list[str] = []
    stable_publish_step: str | None = None
    for step_name in (
        "Publish complete stable versioned release",
        "Publish complete nightly rolling release",
    ):
        try:
            step = named_step(workflow, step_name)
        except AssertionError as error:
            errors.append(str(error))
            continue
        if step_name == "Publish complete stable versioned release":
            stable_publish_step = step
        for fragment in (
            "GITHUB_REPOSITORY: ${{ github.repository }}",
            "IS_VERSIONED: ${{ needs.prepare.outputs.is_versioned }}",
            "EXPECTED_ASSETS_FILE: expected-release-assets.txt",
            "EXPECTED_DIGESTS_FILE: expected-release-digests.txt",
            'python3 -I "$GITHUB_WORKSPACE/.github/scripts/release-acceptance-gate.py"',
            "verify-exact-required-gate.py",
            "verify-release-publication-boundary.sh",
        ):
            if fragment not in step:
                errors.append(f"{step_name} is missing required acceptance-gate fragment: {fragment}")
        if step_name == "Publish complete stable versioned release":
            if "recover_release_publication.py" in step or "report_failed_immutable_publication" not in step:
                errors.append("stable publication must report immutable failure without redrafting")
        elif "recover_release_publication.py" not in step:
            errors.append("nightly publication must retain mutable redraft recovery")
        if "gh api --method PATCH" in step:
            errors.append(f"{step_name} must not publish through a bare gh API PATCH")
    if stable_publish_step is not None:
        readiness_check = 'python3 "$GITHUB_WORKSPACE/tools/site-data/validate.py" --require-candidate-ready'
        acceptance_command = 'python3 -I "$GITHUB_WORKSPACE/.github/scripts/release-acceptance-gate.py"'
        if readiness_check not in stable_publish_step:
            errors.append("stable publication must revalidate readiness immediately before acceptance")
        elif (
            acceptance_command in stable_publish_step
            and stable_publish_step.index(readiness_check)
            > stable_publish_step.index(acceptance_command)
        ):
            errors.append("stable publication readiness recheck must precede acceptance PATCH")
    return errors


def release_acceptance_recovery_errors(workflow: str) -> list[str]:
    """Ensure compensation is armed only after a PATCH can have started."""

    errors: list[str] = []
    acceptance_command = 'python3 -I "$GITHUB_WORKSPACE/.github/scripts/release-acceptance-gate.py"'
    marker = "RELEASE_ACCEPTANCE_PATCH_STARTED_FILE"
    for step_name in (
        "Publish complete stable versioned release",
        "Publish complete nightly rolling release",
    ):
        try:
            step = named_step(workflow, step_name)
        except AssertionError as error:
            errors.append(str(error))
            continue
        required_fragments = (
            f'{marker}="$RUNNER_TEMP/release-acceptance-patch-started-$RELEASE_ID"',
            f'rm -f "${marker}"',
            f"export {marker}",
            f'if [[ "$publication_attempted" != "true" && ! -f "${marker}" ]]; then',
        )
        for fragment in required_fragments:
            if fragment not in step:
                errors.append(f"{step_name} is missing PATCH-attempt recovery guard: {fragment}")
        marker_setup = step.find(f"{marker}=")
        handler = "report_failed_immutable_publication" if step_name == "Publish complete stable versioned release" else "redraft_failed_publication"
        trap_setup = step.find(f"trap {handler} ERR")
        command_position = step.find(acceptance_command)
        attempt_position = step.find("publication_attempted=true")
        if marker_setup < 0 or trap_setup < 0 or marker_setup > trap_setup:
            errors.append(f"{step_name} arms recovery before its marker is reset")
        if command_position < 0 or attempt_position < command_position:
            errors.append(f"{step_name} arms unconditional recovery before acceptance PATCH dispatch")
        if f'trap - ERR\n        rm -f "${marker}"' not in step:
            errors.append(f"{step_name} does not clear its PATCH-attempt marker after recovery is disarmed")
    return errors


CANONICAL_RELEASE_SBOM = "SparkEngine-SBOM.spdx.json"
SBOM_ARGUMENT_RE = re.compile(r"""--sbom[ =]+("[^"]*"|'[^']*'|\S+)""")


def release_sbom_name_errors(workflow: str) -> list[str]:
    """Every consumer of the release SBOM must read the file sbom-action wrote.

    The stable bundle verifiers, the signing tests and
    verify_published_stable_release.py consume the published asset
    CANONICAL_RELEASE_SBOM, so the anchore/sbom-action output-file must be that
    name, and every ``--sbom`` argument and anchore/scan-action ``sbom`` input
    in release.yml must name the same file (optionally under
    $GITHUB_WORKSPACE).
    """

    try:
        document = parse_workflow_yaml(workflow)
    except WorkflowError as error:
        return [f"release workflow is not safely parseable: {error}"]
    jobs = document.get("jobs")
    if not isinstance(jobs, dict):
        return ["release workflow must define a jobs mapping"]

    def normalized(value: str) -> str:
        value = value.strip().strip("\"'")
        for prefix in ("$GITHUB_WORKSPACE/", "${GITHUB_WORKSPACE}/", "${{ github.workspace }}/"):
            if value.startswith(prefix):
                return value[len(prefix):]
        return value

    errors: list[str] = []
    outputs: list[str] = []
    consumers: list[tuple[str, str]] = []
    for job_id, job in jobs.items():
        steps = job.get("steps") if isinstance(job, dict) else None
        for step in steps if isinstance(steps, list) else []:
            if not isinstance(step, dict):
                continue
            label = f"{job_id}: {step.get('name', step.get('uses', '<unnamed step>'))}"
            uses = str(step.get("uses", ""))
            inputs = step.get("with") if isinstance(step.get("with"), dict) else {}
            if uses.startswith("anchore/sbom-action@"):
                outputs.append(str(inputs.get("output-file", "")))
            if uses.startswith("anchore/scan-action@") and "sbom" in inputs:
                consumers.append((label, normalized(str(inputs["sbom"]))))
            run = step.get("run")
            if isinstance(run, str):
                for match in SBOM_ARGUMENT_RE.finditer(run):
                    consumers.append((label, normalized(match.group(1))))

    if outputs != [CANONICAL_RELEASE_SBOM]:
        errors.append(
            f"release.yml must generate exactly one SBOM with output-file {CANONICAL_RELEASE_SBOM}, found {outputs}"
        )
    if not consumers:
        errors.append("release.yml has no SBOM consumer (--sbom argument or scan-action sbom input)")
    for label, name in consumers:
        if name != CANONICAL_RELEASE_SBOM:
            errors.append(f"{label} reads SBOM {name!r}, but sbom-action writes {CANONICAL_RELEASE_SBOM!r}")
    return errors


def release_package_gate_errors(workflow: str) -> list[str]:
    """Reject advisory or error-suppressing release-package validation paths."""

    try:
        document = parse_workflow_yaml(workflow)
    except WorkflowError as error:
        return [f"release package workflow is not safely parseable: {error}"]

    errors: list[str] = []
    jobs = document.get("jobs")
    if not isinstance(jobs, dict):
        return ["release package workflow must define a jobs mapping"]
    if "defaults" in document:
        errors.append("release package workflow must not use workflow-wide defaults")

    required_steps = {
        "Validate external package consumption": (
            "cmake --install",
            "ctest --test-dir smoke-build",
            "--no-tests=error",
        ),
        "Build every template against the installed SDK": ("VerifyInstalledTemplates.cmake",),
        "Validate staged package executable BOM": ("ValidateStagedPackageExecutables.cmake",),
        "Generate CPack packages": ("cpack",),
        "Extract and smoke-test portable package": (
            "validate-extracted-package.py --preflight-archive",
            "--package-root",
            "ctest --test-dir package-smoke-build",
            "--no-tests=error",
            "VerifyInstalledTemplates.cmake",
        ),
    }

    for job_name, expected_shell in (
        ("build-windows", "pwsh"),
        ("build-linux", None),
        ("build-macos", None),
    ):
        job = jobs.get(job_name)
        if not isinstance(job, dict):
            errors.append(f"{job_name} is missing or not a mapping")
            continue
        for field in ("if", "continue-on-error", "defaults"):
            if field in job:
                errors.append(f"{job_name} package gate must not define {field}")

        steps = job.get("steps")
        if not isinstance(steps, list):
            errors.append(f"{job_name} package gate must define a steps sequence")
            continue

        for step_name, fragments in required_steps.items():
            matches = [
                step
                for step in steps
                if isinstance(step, dict) and step.get("name") == step_name
            ]
            if len(matches) != 1:
                errors.append(f"{job_name} must define {step_name!r} exactly once")
                continue
            step = matches[0]
            for field in ("if", "continue-on-error", "defaults"):
                if field in step:
                    errors.append(f"{job_name}/{step_name} must not define {field}")
            if expected_shell is None:
                if "shell" in step:
                    errors.append(f"{job_name}/{step_name} must use the runner default shell")
            elif step.get("shell") != expected_shell:
                errors.append(
                    f"{job_name}/{step_name} must use exact shell: {expected_shell}"
                )

            run = step.get("run")
            if not isinstance(run, str):
                errors.append(f"{job_name}/{step_name} must have a runnable command block")
                continue
            for fragment in fragments:
                if fragment not in run:
                    errors.append(f"{job_name}/{step_name} is missing {fragment!r}")
            if re.search(r"\|\|\s*(?:true|:)\b", run):
                errors.append(f"{job_name}/{step_name} suppresses a package-gate failure")
            if expected_shell is None and re.search(
                r"(?mi)^\s*set\s+\+(?:e\b|o\s+(?:errexit|pipefail)\b)", run
            ):
                errors.append(f"{job_name}/{step_name} disables POSIX error propagation")

    return errors


def release_run_timestamp_errors(workflow: str) -> list[str]:
    """Require release metadata to use the authenticated workflow-run record."""

    errors: list[str] = []
    if "github.run_started_at" in workflow:
        errors.append("release metadata must not use the undefined github.run_started_at context")

    step_name = "Resolve workflow run start time"
    try:
        timestamp_step = named_step(workflow, step_name)
    except AssertionError as error:
        return [*errors, str(error)]

    required_fragments = (
        "id: run-start",
        "GH_TOKEN: ${{ github.token }}",
        "GITHUB_REPOSITORY: ${{ github.repository }}",
        "GITHUB_RUN_ID: ${{ github.run_id }}",
        "set -euo pipefail",
        'gh api "repos/${GITHUB_REPOSITORY}/actions/runs/${GITHUB_RUN_ID}"',
        "--jq '.run_started_at // empty'",
        '[[ ! "$RUN_STARTED_AT" =~ ^[0-9]{4}-[0-9]{2}-[0-9]{2}T',
        "exit 1",
        "printf 'started_at=%s\\n' \"$RUN_STARTED_AT\" >> \"$GITHUB_OUTPUT\"",
    )
    for fragment in required_fragments:
        if timestamp_step.count(fragment) != 1:
            errors.append(f"release run timestamp step is missing/duplicating {fragment}")
    if re.search(
        r'''(?mx)^\s+(?:continue-on-error|'continue-on-error'|"continue-on-error")\s*:''',
        timestamp_step,
    ):
        errors.append("release run timestamp lookup must not continue on error")

    output_reference = "${{ steps.run-start.outputs.started_at }}"
    if workflow.count(output_reference) != 2:
        errors.append("stable and nightly release bodies must use the exact run timestamp output")

    ordered_step_names = [name for name, _block in step_blocks(workflow)]
    try:
        timestamp_position = ordered_step_names.index(step_name)
        stable_position = ordered_step_names.index(
            "Stage new or interrupted stable versioned release as draft"
        )
        nightly_position = ordered_step_names.index("Stage nightly rolling release as draft")
    except ValueError as error:
        errors.append(f"release timestamp ordering is incomplete: {error}")
    else:
        if timestamp_position >= stable_position or timestamp_position >= nightly_position:
            errors.append("release run timestamp must be resolved before either release body is staged")

    return errors


def standard_test_evidence_errors(workflow: str) -> list[str]:
    """Reject stale or partial primary-lane test evidence."""

    errors: list[str] = []
    job_names = (
        "build-windows-vs2022",
        "build-windows-vs2026",
        "build-linux-gcc",
        "build-linux-clang",
        "build-macos",
    )
    expected_conditions = {
        "build-windows-vs2022": "always() && matrix.config == 'Release'",
        "build-windows-vs2026": "always() && matrix.config == 'Release'",
        "build-linux-gcc": "always()",
        "build-linux-clang": "always()",
        "build-macos": "always() && matrix.config == 'Release'",
    }
    scrub_fragments = (
        "rm -f",
        "build/SparkTests-junit.xml",
        "build/SparkTests.log",
        "build/SparkTests-output.log",
        "build/ctest-junit.xml",
        "build/*-process-smoke.log",
        "build/*-process-smoke.json",
        "build/*-process-smoke.xml",
    )
    summary_checks = (
        "test -s build/SparkTests-junit.xml",
        "test -s build/SparkTests.log",
        "test -s build/SparkTests-output.log",
        "test -s build/ctest-junit.xml",
    )
    upload_paths = (
        "build/SparkTests-junit.xml",
        "build/SparkTests.log",
        "build/SparkTests-output.log",
        "build/ctest-junit.xml",
    )

    for job_name in job_names:
        try:
            job = yaml_section(workflow, job_name, indent=2)
        except AssertionError as error:
            errors.append(str(error))
            continue

        ordered_names = [name for name, _block in step_blocks(job)]
        restore_step_names = {
            "build-windows-vs2022": "Restore sccache cache",
            "build-windows-vs2026": "Restore sccache cache",
        }
        restore_name = restore_step_names.get(job_name, "Restore build directory")
        required_names = (
            restore_name,
            "Scrub restored test evidence",
            "Validate and summarize test statistics",
            "Upload machine-readable test results",
        )
        try:
            positions = {name: ordered_names.index(name) for name in required_names}
        except ValueError as error:
            errors.append(f"{job_name} test-evidence steps are incomplete: {error}")
            continue
        if positions["Scrub restored test evidence"] != positions[restore_name] + 1:
            errors.append(f"{job_name} must scrub test evidence immediately after cache restore")
        if not (
            positions["Scrub restored test evidence"]
            < positions["Validate and summarize test statistics"]
            < positions["Upload machine-readable test results"]
        ):
            errors.append(f"{job_name} test-evidence steps are out of order")

        try:
            scrub = named_step(job, "Scrub restored test evidence")
            summary = named_step(job, "Validate and summarize test statistics")
            upload = named_step(job, "Upload machine-readable test results")
        except AssertionError as error:
            errors.append(str(error))
            continue

        if not exact_field(scrub, "if", "always()", indent=6):
            errors.append(f"{job_name} test-evidence scrub must run under exact if: always()")
        if re.search(r"(?m)^\s+['\"]?continue-on-error['\"]?:", scrub):
            errors.append(f"{job_name} test-evidence scrub suppresses failure")
        for fragment in scrub_fragments:
            if scrub.count(fragment) != 1:
                errors.append(f"{job_name} test-evidence scrub is missing/duplicating {fragment}")

        summarizer_position = summary.find("summarize-test-results.py")
        if summarizer_position < 0:
            errors.append(f"{job_name} test statistics summarizer is missing")
        for command in summary_checks:
            if summary.count(command) != 1:
                errors.append(f"{job_name} summary is missing/duplicating {command}")
            elif summary.find(command) > summarizer_position:
                errors.append(f"{job_name} validates {command} after statistics are generated")

        expected_condition = expected_conditions[job_name]
        if not exact_field(summary, "if", expected_condition, indent=6):
            errors.append(
                f"{job_name} summary must run under exact if: {expected_condition}"
            )
        if not exact_field(upload, "if", expected_condition, indent=6):
            errors.append(
                f"{job_name} test-evidence upload must run under exact if: {expected_condition}"
            )

        for path in upload_paths:
            if upload.count(path) != 1:
                errors.append(f"{job_name} upload is missing/duplicating {path}")
        if upload.count("if-no-files-found: error") != 1:
            errors.append(f"{job_name} test-evidence upload must fail when no files exist")

    return errors


def sde_cpu_floor_contract_errors(workflow: str) -> list[str]:
    """The required Release jobs must run the pinned below-floor process test."""

    errors: list[str] = []
    try:
        jobs = parse_workflow_yaml(workflow)["jobs"]
    except (ValueError, KeyError) as error:
        return [f"cannot parse CPU-floor workflow: {error}"]
    for job_name, platform, sha256, hash_command in (
        (
            "build-windows-vs2022",
            "win",
            "74e626ede09b0baa5011fc9e51b58627ea92c3fc0bae5fd7db34b490f335f651",
            "Get-FileHash -Algorithm SHA256",
        ),
        (
            "build-linux-gcc",
            "lin",
            "94e97d623fec54385686e1e7ba65ebc9941748c05ee451423948334892bf2b50",
            "sha256sum -c -",
        ),
    ):
        job = jobs.get(job_name)
        if not isinstance(job, dict) or job.get("continue-on-error"):
            errors.append(f"{job_name} is missing or advisory")
            continue
        steps = [step for step in job.get("steps", []) if isinstance(step, dict)]
        names = [step.get("name") for step in steps]
        install_name = "Install Intel SDE 10.13.1 for CPU-floor process test"
        test_name = "Refuse a below-floor CPU under Intel SDE"
        if names.count(install_name) != 1 or names.count(test_name) != 1:
            errors.append(f"{job_name} must install SDE and run exactly one process test")
            continue
        install = steps[names.index(install_name)]
        run = steps[names.index(test_name)]
        configure_name = "Configure CMake (VS 2022 / v143)" if platform == "win" else "Configure CMake"
        build_name = "Build" if platform == "win" else "Build all targets"
        if names.count(configure_name) != 1 or names.count(build_name) != 1:
            errors.append(f"{job_name} configure/build steps are missing or duplicated")
            continue
        configure_index = names.index(configure_name)
        build_index = names.index(build_name)
        if not (names.index(install_name) < configure_index < build_index < names.index(test_name)):
            errors.append(f"{job_name} SDE install/test order changed")
        if install.get("if") != "matrix.config == 'Release'" or run.get("if") != "matrix.config == 'Release'":
            errors.append(f"{job_name} SDE gate is not bound to Release")
        if install.get("continue-on-error") or run.get("continue-on-error"):
            errors.append(f"{job_name} suppresses an SDE failure")
        install_script = str(install.get("run", ""))
        test_script = str(run.get("run", ""))
        configure_script = str(steps[configure_index].get("run", ""))
        url = f"https://downloadmirror.intel.com/924984/sde-external-10.13.1-2026-07-28-{platform}.tar.xz"
        if url not in install_script or sha256 not in install_script:
            errors.append(f"{job_name} SDE URL or archive hash changed")
        extraction = "python .github/scripts/extract_sde_archive.py" if platform == "win" else "tar -xf"
        if (
            hash_command not in install_script
            or extraction not in install_script
            or install_script.index(hash_command) > install_script.index(extraction)
        ):
            errors.append(f"{job_name} does not verify SDE before extraction")
        if platform == "win":
            extraction_index = install_script.find(extraction)
            if (
                extraction_index < 0
                or "if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }" not in install_script[extraction_index:]
                or "Get-ChildItem -LiteralPath $unpacked" not in install_script[extraction_index:]
            ):
                errors.append(f"{job_name} does not propagate streaming SDE extraction failure")
        if "-DSPARK_SDE_EXECUTABLE=" not in configure_script:
            errors.append(f"{job_name} does not register the SDE CTest")
        if (
            "^CpuFloor_BelowFloorStartupRefused$" not in test_script
            or "--no-tests=error" not in test_script
            or "--output-on-failure" not in test_script
        ):
            errors.append(f"{job_name} SDE CTest selector is not fail-closed")
    return errors


def required_workflow_errors(workflow: str) -> list[str]:
    """Conservatively parse the fail-closed sanitizer/aggregation YAML contract."""

    errors: list[str] = []
    if re.search(r"(?m)^\s*<<:\s*|:\s*[&*][A-Za-z_][A-Za-z0-9_-]*\s*$", workflow):
        errors.append("YAML anchors, aliases, and merge keys are forbidden in required workflow semantics")
    try:
        triggers = yaml_section(workflow, "on", indent=0)
    except AssertionError as exc:
        errors.append(str(exc))
        triggers = ""
    if re.search(r"(?m)^\s+['\"]?paths(?:-ignore)?['\"]?:\s*", triggers):
        errors.append("workflow trigger path filters may bypass required evidence")
    try:
        concurrency = yaml_section(workflow, "concurrency", indent=0)
    except AssertionError as exc:
        errors.append(str(exc))
        concurrency = ""
    if concurrency:
        expected_cancel = "${{ github.event_name == 'pull_request' }}"
        if not exact_field(concurrency, "cancel-in-progress", expected_cancel, indent=2):
            errors.append("push evidence must not be cancelled by workflow concurrency")
        if "|| github.sha }}" not in concurrency:
            errors.append("workflow concurrency group is not bound to the pushed SHA")

    errors.extend(standard_test_evidence_errors(workflow))
    errors.extend(sde_cpu_floor_contract_errors(workflow))

    try:
        validation = yaml_section(workflow, "validate-ci-tools", indent=2)
        wrapper_harness = named_step(
            validation, "Test granular SparkTests wrapper failure recovery"
        )
    except AssertionError as error:
        errors.append(str(error))
    else:
        if re.search(
            r"(?m)^\s+['\"]?(?:if|continue-on-error)['\"]?:", wrapper_harness
        ):
            errors.append("SparkTests wrapper recovery harness is conditional or suppresses failure")
        if not exact_field(
            wrapper_harness,
            "run",
            "python3 .github/scripts/test-run-spark-tests.py",
            indent=6,
        ):
            errors.append("SparkTests wrapper recovery harness command is not exact")

    # TSan's budget is larger: on the 4-vCPU hosted runner its full suite needs ~2,400-2,700 s (owner
    # decision 2026-10-01, run 36811181228 timed out at 1800 s with 6,895 tests done); ASan fits 1800 s.
    for sanitizer, run_name, verify_name, job_minutes, process_seconds in (
        ("asan", "Run Tests under ASan + UBSan + LSan", "Verify published ASan exact-commit evidence", "90", "1800"),
        ("tsan", "Run Tests under TSan", "Verify published TSan exact-commit evidence", "120", "3000"),
    ):
        job_name = f"build-linux-{sanitizer}"
        try:
            job = yaml_section(workflow, job_name, indent=2)
        except AssertionError as exc:
            errors.append(str(exc))
            continue
        if not exact_field(job, "timeout-minutes", job_minutes):
            errors.append(f"{job_name} must have exactly timeout-minutes: {job_minutes}")
        if re.search(r"(?m)^    ['\"]?(?:if|continue-on-error|strategy)['\"]?:", job):
            errors.append(f"{job_name} has a bypassing job-level directive")
        if re.search(r"(?m)^\s+['\"]?matrix['\"]?:\s*", job):
            errors.append(f"{job_name} must not be expanded through a matrix")

        try:
            runner = named_step(job, run_name)
        except AssertionError as exc:
            errors.append(str(exc))
            runner = ""
        if runner:
            if re.search(r"(?m)^\s+['\"]?(?:if|continue-on-error)['\"]?:", runner):
                errors.append(f"{run_name} has a conditional/error bypass")
            if re.search(r"\|\|\s*true\b", runner):
                errors.append(f"{run_name} suppresses a runner failure")
            if (
                len(re.findall(r"(?<![A-Za-z0-9_-])--timeout-seconds\s+[^\s\\]+", runner)) != 1
                or runner.count(f"--timeout-seconds {process_seconds}") != 1
            ):
                errors.append(f"{run_name} must use one exact process timeout")
            if len(re.findall(r"(?<![A-Za-z0-9_-])--warn-is-error(?![=A-Za-z0-9_-])", runner)) != 1:
                errors.append(f"{run_name} must use --warn-is-error exactly once")
            if (
                len(re.findall(r"(?<![A-Za-z0-9_-])--shuffle(?:\s+[^\s\\]+|=[^\s\\]+)", runner)) != 1
                or len(re.findall(r"(?<![A-Za-z0-9_-])--shuffle\s+123(?![0-9])", runner)) != 1
            ):
                errors.append(f"{run_name} must use --shuffle 123 exactly once")
            if re.search(r"--(?:retry|retries)(?:\b|=)", runner):
                errors.append(f"{run_name} must not enable retries")
            for fragment in (
                f"--sanitizer {sanitizer}",
                '--expected-sha "${{ github.sha }}"',
                '--run-id "${{ github.run_id }}"',
                '--run-attempt "${{ github.run_attempt }}"',
                '--job "${{ github.job }}"',
                "--expected-selector all",
                "--minimum-tests 6900",
                f"--timeout-seconds {process_seconds}",
            ):
                if runner.count(fragment) != 1:
                    errors.append(f"{run_name} is missing/duplicating {fragment}")

        try:
            published = named_step(job, verify_name)
        except AssertionError as exc:
            errors.append(str(exc))
            published = ""
        if published:
            if re.search(r"(?m)^\s+['\"]?(?:if|continue-on-error)['\"]?:", published) or re.search(r"\|\|\s*true\b", published):
                errors.append(f"{verify_name} is conditional or suppresses failure")
            expected_fragments = (
                "verify-sanitizer-evidence.py verify-published",
                f"--sanitizer {sanitizer}",
                f"--lane linux-{sanitizer}",
                f"--job build-linux-{sanitizer}",
                '--expected-sha "${{ github.sha }}"',
                '--run-id "${{ github.run_id }}"',
                '--run-attempt "${{ github.run_attempt }}"',
                f"--timeout-seconds {process_seconds}",
                "--minimum-tests 6900",
            )
            for fragment in expected_fragments:
                if published.count(fragment) != 1:
                    errors.append(f"{verify_name} is missing/duplicating {fragment}")
            if len(re.findall(r"(?<![A-Za-z0-9_-])--timeout-seconds\s+[^\s\\]+", published)) != 1:
                errors.append(f"{verify_name} duplicates or ambiguously overrides its timeout")

    # OPS-100A: TelemetrySpool runs inside security-runtime, reusing that job's
    # Linux Shipping SparkTests build. It must run exactly once in the whole
    # workflow, so it can neither vanish nor come back as a second job that
    # compiles SparkTests cold again; the step itself is pinned below with the
    # other security-runtime steps.
    if len(re.findall(r"-R '\^TelemetrySpool\$'", workflow)) != 1:
        errors.append("the TelemetrySpool selector must run in exactly one workflow step")
    if re.search(r"(?m)^  telemetry-integration:", workflow):
        errors.append("telemetry-integration must stay folded into security-runtime, not rebuild SparkTests")

    # SEC-100: the security-runtime and network-integration lanes run in the
    # Linux Shipping configuration, and every selector or label runs under
    # --no-tests=error so an empty selection cannot pass.
    security_lanes = (
        (
            "security-runtime",
            (
                (
                    "Configure Linux Shipping security tests",
                    ("set -o pipefail", "cmake --preset linux-shipping -DBUILD_TESTS=ON"),
                ),
                (
                    "Build security runtime targets",
                    (
                        "set -o pipefail",
                        "cmake --build --preset linux-shipping",
                        "SparkTests SparkCrashReporterManifestTests SparkCrashReporterConsentTests",
                        "SparkCrashReporterFakeGh",
                    ),
                ),
                (
                    "Run RemoteAdmin selectors",
                    (
                        "set -o pipefail",
                        "ctest --test-dir build/linux-shipping",
                        "--output-on-failure",
                        "--no-tests=error",
                        "-R RemoteAdmin",
                    ),
                ),
                (
                    "Run security runtime labels",
                    (
                        "set -o pipefail",
                        "for label in remote-admin gateway crash-security; do",
                        "ctest --test-dir build/linux-shipping",
                        "--output-on-failure",
                        "--no-tests=error",
                        '-L "^${label}\\$"',
                    ),
                ),
                (
                    "Run telemetry spool integration test",
                    (
                        "set -o pipefail",
                        "ctest --test-dir build/linux-shipping",
                        "--output-on-failure",
                        "--no-tests=error",
                        "-R '^TelemetrySpool$'",
                        "2>&1 | tee telemetry-tests.log",
                    ),
                ),
                # OPS-100 c2/c3: the build-id symbolication canary.
                (
                    "Run crash-canary label",
                    (
                        "set -o pipefail",
                        "ctest --test-dir build/linux-shipping",
                        "--output-on-failure",
                        "--no-tests=error",
                        "-L '^crash-canary$'",
                        "2>&1 | tee security-crash-canary.log",
                    ),
                ),
            ),
        ),
        (
            "network-integration",
            (
                (
                    "Configure Linux Shipping network integration",
                    ("set -o pipefail", "cmake --preset linux-shipping -DBUILD_TESTS=ON"),
                ),
                (
                    "Build network integration processes",
                    (
                        "set -o pipefail",
                        "cmake --build --preset linux-shipping",
                        "SparkAutomation SparkServer SparkGateway SparkGame SparkGatewayTopologyProbe",
                        "SparkDaemon SparkOrchestrator SparkCollabServer",
                    ),
                ),
                (
                    "Run server/gateway process smoke",
                    (
                        "set -o pipefail",
                        "ctest --test-dir build/linux-shipping",
                        "--output-on-failure",
                        "--no-tests=error",
                        "-R '^SparkServerGatewayProcessSmoke$'",
                    ),
                ),
                (
                    "Run orchestration process smoke",
                    (
                        "set -o pipefail",
                        "ctest --test-dir build/linux-shipping",
                        "--output-on-failure",
                        "--no-tests=error",
                        "-R '^SparkOrchestrationProcessSmoke$'",
                    ),
                ),
            ),
        ),
        # NET-100: the whole network-security label, one invocation, empty fails.
        (
            "network-security",
            (
                (
                    "Configure Linux Shipping network security tests",
                    ("set -o pipefail", "cmake --preset linux-shipping -DBUILD_TESTS=ON"),
                ),
                (
                    "Build network security target",
                    ("set -o pipefail", "cmake --build --preset linux-shipping --target SparkTests"),
                ),
                (
                    "Run network-security label",
                    (
                        "set -o pipefail",
                        "ctest --test-dir build/linux-shipping",
                        "--output-on-failure",
                        "--no-tests=error",
                        "-L '^network-security$'",
                    ),
                ),
            ),
        ),
    )
    for lane, lane_steps in security_lanes:
        try:
            section = yaml_section(workflow, lane, indent=2)
        except AssertionError as exc:
            errors.append(str(exc))
            continue
        if not exact_field(section, "runs-on", "ubuntu-24.04"):
            errors.append(f"{lane} must run on ubuntu-24.04")
        if re.search(r"(?m)^    ['\"]?(?:if|continue-on-error|strategy)['\"]?:", section):
            errors.append(f"{lane} has a bypassing job-level directive")
        if lane == "security-runtime":
            # Folding telemetry must reuse the existing build and budget, and
            # preserve its diagnostics in the shared failure artifact.
            if not exact_field(section, "timeout-minutes", "60"):
                errors.append("security-runtime must have exactly timeout-minutes: 60")
            for command in ("cmake --preset linux-shipping", "cmake --build --preset linux-shipping"):
                if section.count(command) != 1:
                    errors.append(f"security-runtime must run {command} exactly once")
            try:
                error_extract = named_step(section, "Extract security runtime error summary")
            except AssertionError as exc:
                errors.append(str(exc))
            else:
                for fragment in ("if: failure()", ".github/scripts/extract-errors.sh", "telemetry-tests.log"):
                    if error_extract.count(fragment) != 1:
                        errors.append(f"security-runtime error extraction is missing/duplicating {fragment}")
        for step_name, fragments in lane_steps:
            try:
                step = named_step(section, step_name)
            except AssertionError as exc:
                errors.append(str(exc))
                continue
            if re.search(r"(?m)^\s+['\"]?(?:if|continue-on-error)['\"]?:", step):
                errors.append(f"{step_name} has a conditional/error bypass")
            if re.search(r"\|\|\s*true\b", step):
                errors.append(f"{step_name} suppresses failure")
            for fragment in fragments:
                if step.count(fragment) != 1:
                    errors.append(f"{step_name} is missing/duplicating {fragment}")
        try:
            error_upload = named_step(section, f"Upload {lane.replace('-', ' ')} error summary")
        except AssertionError as exc:
            errors.append(str(exc))
        else:
            for fragment in ("if: failure()", f"name: ci-errors-{lane}"):
                if error_upload.count(fragment) != 1:
                    errors.append(f"{lane} error upload is missing/duplicating {fragment}")

    try:
        aggregate = yaml_section(workflow, "aggregate-test-stats", indent=2)
    except AssertionError as exc:
        errors.append(str(exc))
        aggregate = ""
    if aggregate:
        if not exact_field(aggregate, "if", "always()"):
            errors.append("aggregate-test-stats must run under exact if: always()")
        download = ""
        try:
            download = named_step(aggregate, "Download primary-lane test evidence")
        except AssertionError as exc:
            errors.append(str(exc))
        if "continue-on-error" in download:
            errors.append("primary evidence download must fail closed")
        for sanitizer in ("asan", "tsan"):
            step_name = f"Verify downloaded {sanitizer.upper() if sanitizer == 'asan' else 'TSan'} evidence identity"
            # ASAN upper-casing is not the authored display name.
            if sanitizer == "asan":
                step_name = "Verify downloaded ASan evidence identity"
            try:
                block = named_step(aggregate, step_name)
            except AssertionError as exc:
                errors.append(str(exc))
                continue
            if re.search(r"(?m)^\s+['\"]?(?:if|continue-on-error)['\"]?:", block) or re.search(r"\|\|\s*true\b", block):
                errors.append(f"{step_name} is conditional or suppresses failure")
            artifact_root = "${{ github.workspace }}/ci-test-results"
            for fragment in (
                "verify-sanitizer-evidence.py verify-published",
                f'--evidence-dir "{artifact_root}/test-results-linux-{sanitizer}"',
                f'--stats "{artifact_root}/test-results-linux-{sanitizer}/test-stats-linux-{sanitizer}.json"',
                f"--sanitizer {sanitizer}",
                f"--lane linux-{sanitizer}",
                f"--job build-linux-{sanitizer}",
                '--expected-sha "${{ github.sha }}"',
                '--run-id "${{ github.run_id }}"',
                '--run-attempt "${{ github.run_attempt }}"',
                "--allow-prior-attempt",
            ):
                if block.count(fragment) != 1:
                    errors.append(f"{step_name} is missing/duplicating {fragment}")
            if len(re.findall(r"(?<![A-Za-z0-9_-])--timeout-seconds\s+[^\s\\]+", block)) != 1:
                errors.append(f"{step_name} duplicates or ambiguously overrides its timeout")
            # The footer records the producing job's per-process budget (OD-29), so
            # the consumer must verify that exact value, not a stale one.
            producer_seconds = {"asan": "1800", "tsan": "3000"}[sanitizer]
            if not re.search(rf"--timeout-seconds {producer_seconds}(?![0-9])", block):
                errors.append(f"{step_name} must verify the producer's --timeout-seconds {producer_seconds}")
        for dependency in ("build-linux-asan", "build-linux-tsan"):
            if len(re.findall(rf"(?m)^      - {dependency}$", aggregate)) != 1:
                errors.append(f"aggregate-test-stats must need {dependency} exactly once")

    try:
        report = yaml_section(workflow, "report-ci-errors", indent=2)
    except AssertionError as exc:
        errors.append(str(exc))
        report = ""
    if report:
        for lane in ("security-runtime", "network-integration", "network-security"):
            if len(re.findall(rf"(?m)^      - {lane}$", report)) != 1:
                errors.append(f"report-ci-errors must need {lane} exactly once")

    try:
        gate = yaml_section(workflow, "required-ci-gate", indent=2)
    except AssertionError as exc:
        errors.append(str(exc))
        gate = ""
    if gate:
        if not exact_field(gate, "if", "always()"):
            errors.append("required-ci-gate must run under exact if: always()")
        expected_dependencies = list(REQUIRED_CI_JOBS)
        needs_match = re.search(
            r"(?ms)^    needs:\n(?P<body>(?:      - [a-z0-9-]+\n)+)", gate
        )
        actual_dependencies = (
            re.findall(r"(?m)^      - ([a-z0-9-]+)$", needs_match.group("body"))
            if needs_match else []
        )
        if actual_dependencies != expected_dependencies:
            errors.append(
                "required-ci-gate must preserve the exact ordered "
                f"{len(REQUIRED_CI_JOBS)}-job dependency inventory"
            )
        try:
            verifier = named_step(gate, "Verify every required job succeeded")
        except AssertionError as exc:
            errors.append(str(exc))
        else:
            if re.search(r"(?m)^\s+['\"]?(?:if|continue-on-error)['\"]?:", verifier):
                errors.append("required-ci-gate verifier has a conditional/error bypass")
            required_environment = (
                "NEEDS_JSON: ${{ toJSON(needs) }}",
                f"EXPECTED_REQUIRED_JOBS_JSON: '{REQUIRED_CI_JOBS_JSON}'",
                "DEFERRED_REQUIRED_FAILURES_JSON: '{}'",
            )
            if verifier.count("env:") != 1 or any(
                verifier.count(fragment) != 1 for fragment in required_environment
            ):
                errors.append("required-ci-gate verifier must consume the exact needs and deferred-failure policy once")
            if not exact_field(
                verifier,
                "run",
                "python3 .github/scripts/verify-required-jobs.py --json-out required-ci-gate.json",
                indent=8,
            ):
                errors.append("required-ci-gate verifier must run the exact required-job script")
        try:
            upload = named_step(gate, "Upload Required CI Gate record")
        except AssertionError as exc:
            errors.append(str(exc))
        else:
            # The record must survive a red gate: the upload runs under
            # always() after the verifier exits non-zero, targets the exact
            # SHA, and fails loudly if the verifier produced no record.
            required_upload_fields = (
                ("if", "always()"),
                ("name", "required-ci-gate-${{ github.sha }}-${{ github.run_attempt }}"),
                ("path", "required-ci-gate.json"),
                ("if-no-files-found", "error"),
            )
            for field, value in required_upload_fields:
                indent = 8 if field == "if" else 10
                if not exact_field(upload, field, value, indent=indent):
                    errors.append(f"required-ci-gate record upload must set exact {field}: {value}")
            if "continue-on-error" in upload:
                errors.append("required-ci-gate record upload must not suppress its own failure")
            verifier_position = gate.find("- name: Verify every required job succeeded")
            if verifier_position < 0 or gate.index("- name: Upload Required CI Gate record") < verifier_position:
                errors.append("required-ci-gate record upload must run after the verifier")
    return errors


def required_job_bypass_errors(document: dict) -> list[str]:
    """Reject step-level error bypasses and unreviewed suppressions in required jobs.

    A step-level ``continue-on-error`` lets its job report ``success`` to the
    Required CI Gate after the step failed, and an unreviewed ``|| true`` turns
    a failed scan into a reassuring value. Both are invisible to the gate's
    ``needs.*.result`` check, so they must be rejected structurally.
    """

    errors: list[str] = []
    jobs = document.get("jobs")
    if not isinstance(jobs, dict):
        return ["workflow has no jobs mapping"]
    seen: set[tuple[str, str, str]] = set()
    for job_id in REQUIRED_CI_JOBS:
        job = jobs.get(job_id)
        if not isinstance(job, dict):
            errors.append(f"required job {job_id} is missing")
            continue
        steps = job.get("steps")
        if not isinstance(steps, list) or not steps:
            errors.append(f"required job {job_id} has no steps")
            continue
        for index, step in enumerate(steps):
            if not isinstance(step, dict):
                errors.append(f"{job_id} step #{index} is not a mapping")
                continue
            name = str(step.get("name") or step.get("uses") or f"#{index}")
            if "continue-on-error" in step:
                errors.append(f"{job_id} step {name!r} declares continue-on-error")
            run = step.get("run")
            if not isinstance(run, str):
                continue
            for line in run.splitlines():
                stripped = line.strip()
                if stripped.startswith("#") or not FAILURE_SUPPRESSION.search(stripped):
                    continue
                key = (job_id, name, stripped)
                seen.add(key)
                if key not in REVIEWED_REQUIRED_JOB_SUPPRESSIONS:
                    errors.append(f"{job_id} step {name!r} suppresses a failure without review: {stripped}")
    for stale in sorted(REVIEWED_REQUIRED_JOB_SUPPRESSIONS - seen):
        errors.append(f"reviewed suppression no longer exists; remove it from the allowlist: {stale}")
    return errors


def shell_is_errexit(shell: object) -> bool:
    """True when a GitHub Actions ``shell:`` value stops on the first failing command.

    The built-in ``bash`` and ``sh`` keywords expand to ``-eo pipefail`` / ``-e``;
    a custom ``{0}`` template must carry an explicit short-option cluster with ``e``.
    Any other built-in (pwsh, python, cmd) is not a bash errexit shell.
    """

    if not isinstance(shell, str):
        return False
    words = shell.split()
    if words in (["bash"], ["sh"]):
        return True
    if "{0}" not in words or words[0].rsplit("/", 1)[-1] not in ("bash", "sh"):
        return False
    return any(re.fullmatch(r"-[a-zA-Z]*e[a-zA-Z]*", word) for word in words[1:])


def validate_all_ci_coverage_errors(document: dict, validate_all: str) -> list[str]:
    """Every validate-all check is invoked fail-closed by a required job, or is listed advisory."""

    errors: list[str] = []
    scripts = re.findall(r'(?m)^\s*run_check\s+"[^"]*"\s+"([^"]+)"', validate_all)
    if not scripts:
        return ["validate-all.sh declares no run_check invocations"]
    jobs = document.get("jobs")
    if not isinstance(jobs, dict):
        return ["workflow has no jobs mapping"]
    for script in scripts:
        if script in VALIDATE_ALL_ADVISORY_CHECKS:
            continue
        invocation = VALIDATE_ALL_REQUIRED_INVOCATIONS.get(script)
        if invocation is None:
            errors.append(f"{script} is neither invoked by a required job nor listed advisory")
            continue
        job_id, command = invocation
        job = jobs.get(job_id)
        if job_id not in REQUIRED_CI_JOBS or not isinstance(job, dict):
            errors.append(f"{script} maps to {job_id}, which is not a required job")
            continue
        if "continue-on-error" in job:
            errors.append(f"{script}: required job {job_id} declares continue-on-error")
        invoking = [
            step
            for step in job.get("steps") or []
            if isinstance(step, dict)
            and isinstance(step.get("run"), str)
            and any(line.strip() == command for line in step["run"].splitlines())
        ]
        if len(invoking) != 1:
            errors.append(f"{script}: {job_id} has {len(invoking)} steps running exactly {command!r}")
            continue
        step = invoking[0]
        for field in ("if", "continue-on-error"):
            if field in step:
                errors.append(f"{script}: {job_id} step {step.get('name')!r} declares {field}")
        if re.search(r"(?m)^\s*set\s+\+e\b", step["run"]):
            errors.append(f"{script}: {job_id} step {step.get('name')!r} disables errexit")
        # The effective shell must abort on the first failing command, otherwise a
        # multi-line run can mask the check's exit status behind a later line.
        shell_sources = (
            (f"step {step.get('name')!r}", step.get("shell")),
            ("job defaults.run.shell", ((job.get("defaults") or {}).get("run") or {}).get("shell")),
            ("workflow defaults.run.shell", ((document.get("defaults") or {}).get("run") or {}).get("shell")),
        )
        for origin, shell in shell_sources:
            if shell is not None and not shell_is_errexit(shell):
                errors.append(f"{script}: {job_id} {origin} uses shell {shell!r} without errexit")
    for stale in sorted((set(VALIDATE_ALL_REQUIRED_INVOCATIONS) | set(VALIDATE_ALL_ADVISORY_CHECKS)) - set(scripts)):
        errors.append(f"{stale} is no longer run by validate-all.sh; remove its CI coverage entry")
    for overlap in sorted(set(VALIDATE_ALL_REQUIRED_INVOCATIONS) & set(VALIDATE_ALL_ADVISORY_CHECKS)):
        errors.append(f"{overlap} is listed as both required and advisory")
    return errors


def experimental_mingw_lane_errors(document: dict) -> list[str]:
    """Keep the MinGW/Wine lane manual, advisory, labeled experimental and out of the gate."""

    errors: list[str] = []
    jobs = document.get("jobs")
    if not isinstance(jobs, dict):
        return ["workflow has no jobs mapping"]
    lane = jobs.get(MINGW_WINE_JOB)
    if not isinstance(lane, dict):
        return [f"{MINGW_WINE_JOB} job is missing"]
    if lane.get("if") != "github.event_name == 'workflow_dispatch'":
        errors.append(f"{MINGW_WINE_JOB} is not workflow_dispatch-only")
    if lane.get("continue-on-error") is not True:
        errors.append(f"{MINGW_WINE_JOB} does not declare job-level continue-on-error: true")
    if "experimental" not in str(lane.get("name") or ""):
        errors.append(f"{MINGW_WINE_JOB} display name does not say experimental")
    steps = lane.get("steps", [])
    for identity, command in (
            ("mingw-configure", "cmake --preset linux-mingw-release"),
            ("mingw-engine", "cmake --build build/linux-mingw-release --target SparkEngine --parallel $(nproc)"),
            ("mingw-editor", "cmake --build build/linux-mingw-release --target SparkEditor --parallel $(nproc)"),
            ("mingw-tests-build", "cmake --build build/linux-mingw-release --parallel $(nproc)"),
            ("mingw-setup", "bash tools/setup-mingw-wine.sh --dxvk-only")):
        matches = [step for step in steps if step.get("id") == identity]
        if len(matches) != 1 or command not in matches[0].get("run", "") or matches[0].get("continue-on-error"):
            errors.append(f"{MINGW_WINE_JOB}: missing fail-closed {identity} producer")
    for step_id, phase, dependency in (("mingw-engine-smoke", "engine", "mingw-engine"),
                                       ("mingw-editor-smoke", "editor", "mingw-editor"),
                                       ("mingw-tests", "tests", "mingw-tests-build")):
        matches = [step for step in steps if step.get("id") == step_id]
        guard = ("${{ !cancelled() && steps.mingw-setup.outcome == 'success' && steps."
                 + dependency + ".outcome == 'success' }}")
        if len(matches) != 1:
            errors.append(f"{MINGW_WINE_JOB}: missing {phase} execution")
            continue
        step = matches[0]
        expected = f"python3 .github/scripts/mingw-wine-smoke.py {phase}"
        if phase == "tests":
            expected = ('set -o pipefail\nexport SPARK_TEST_EXCLUDE="$(python3 .github/scripts/mingw-wine-smoke.py exclusions)"\n'
                        + expected + ' 2>&1 | tee wine-test-results.txt')
        if (step.get("run", "").strip() != expected or step.get("if") != guard
                or step.get("continue-on-error") or not isinstance(step.get("timeout-minutes"), int)):
            errors.append(f"{MINGW_WINE_JOB}: {phase} smoke must execute bounded and fail closed")
    summary = [step for step in steps if step.get("name") == "Summarize experimental MinGW execution"]
    if (len(summary) != 1 or summary[0].get("if") != "always()"
            or summary[0].get("run") != "python3 .github/scripts/mingw-wine-smoke.py summary"
            or summary[0].get("continue-on-error")):
        errors.append(f"{MINGW_WINE_JOB}: missing unconditional execution summary")
    elif summary[0].get("env") != {
            "MINGW_CONFIGURED": "${{ steps.mingw-configure.outcome }}",
            "MINGW_ENGINE_BUILT": "${{ steps.mingw-engine.outcome }}",
            "MINGW_EDITOR_BUILT": "${{ steps.mingw-editor.outcome }}",
            "MINGW_TESTS_BUILT": "${{ steps.mingw-tests-build.outcome }}"}:
        errors.append(f"{MINGW_WINE_JOB}: summary must consume actual build outcomes")
    upload = [step for step in steps if step.get("with", {}).get("name") == "mingw-wine-test-results"]
    if (len(upload) != 1 or upload[0].get("if") != "always()"
            or "build/mingw-wine-evidence/" not in upload[0].get("with", {}).get("path", "")
            or upload[0].get("with", {}).get("if-no-files-found") != "error"):
        errors.append(f"{MINGW_WINE_JOB}: missing fail-closed evidence artifact")
    gate = jobs.get("required-ci-gate")
    if not isinstance(gate, dict):
        errors.append("required-ci-gate job is missing")
        return errors
    if MINGW_WINE_JOB in (gate.get("needs") or []):
        errors.append(f"{MINGW_WINE_JOB} is a required-ci-gate dependency")
    for step in gate.get("steps") or []:
        env = step.get("env") if isinstance(step, dict) else None
        inventory = env.get("EXPECTED_REQUIRED_JOBS_JSON") if isinstance(env, dict) else None
        if isinstance(inventory, str) and MINGW_WINE_JOB in json.loads(inventory):
            errors.append(f"{MINGW_WINE_JOB} is in EXPECTED_REQUIRED_JOBS_JSON")
    return errors


REPRODUCIBILITY_JOB = "reproducibility-windows"
REPRODUCIBILITY_TOOL = "tools/compare_build_outputs.py"
REPRODUCIBILITY_DIAGNOSTICS = ".github/scripts/compare_windows_shipping_repro.py"


def reproducibility_windows_errors(document: dict) -> list[str]:
    """BLD-100: two clean windows-shipping builds in different trees are compared, fail-closed."""

    jobs = document.get("jobs")
    if not isinstance(jobs, dict):
        return ["workflow has no jobs mapping"]
    job = jobs.get(REPRODUCIBILITY_JOB)
    if not isinstance(job, dict):
        return [f"{REPRODUCIBILITY_JOB} job is missing"]
    errors: list[str] = []
    if job.get("runs-on") != "windows-2022":
        errors.append(f"{REPRODUCIBILITY_JOB} does not run on windows-2022")
    for field in ("if", "strategy"):
        if field in job:
            errors.append(f"{REPRODUCIBILITY_JOB} declares job-level {field}")
    # Advisory until a hosted run shows equivalent trees: visible as a failed
    # job, but neither a gate dependency nor build-matrix producer coverage.
    if job.get("continue-on-error") is not True:
        errors.append(f"{REPRODUCIBILITY_JOB} does not declare job-level continue-on-error: true")
    if "advisory" not in str(job.get("name") or ""):
        errors.append(f"{REPRODUCIBILITY_JOB} display name does not say advisory")
    gate = jobs.get("required-ci-gate")
    if isinstance(gate, dict) and REPRODUCIBILITY_JOB in (gate.get("needs") or []):
        errors.append(f"{REPRODUCIBILITY_JOB} is a required-ci-gate dependency before a hosted pass")
    if not isinstance(job.get("timeout-minutes"), int) or job["timeout-minutes"] <= 0:
        errors.append(f"{REPRODUCIBILITY_JOB} has no positive timeout-minutes")
    if re.search(r"(?i)\bs?ccache\b|COMPILER_LAUNCHER", json.dumps(job)):
        errors.append(f"{REPRODUCIBILITY_JOB} uses a compiler cache")

    steps = [step for step in job.get("steps") or [] if isinstance(step, dict)]
    checkouts = [
        step for step in steps if str(step.get("uses", "")).startswith("actions/checkout@")
    ]
    paths = [str((step.get("with") or {}).get("path", "")) for step in checkouts]
    if len(checkouts) != 2 or len(set(paths)) != 2 or "" in paths:
        errors.append(f"{REPRODUCIBILITY_JOB} must check out exactly two trees at distinct paths")
    elif any((step.get("with") or {}).get("submodules") != "recursive" for step in checkouts):
        errors.append(f"{REPRODUCIBILITY_JOB} checkouts must include submodules recursively")

    stages: list[str] = []
    for tree, label in zip(paths, ("first", "second")):
        builds = [step for step in steps if step.get("name") == f"Build and stage Shipping in the {label} tree"]
        if len(builds) != 1:
            errors.append(f"{REPRODUCIBILITY_JOB} must build the {tree!r} tree in exactly one step")
            continue
        if "working-directory" in builds[0]:
            errors.append(f"{REPRODUCIBILITY_JOB} {tree!r} build must start at the workspace root")
        run = str(builds[0].get("run", ""))
        required = (
            "set -euo pipefail",
            "physical_parent=$PWD",
            f'source_tree="$physical_parent/{tree}"',
            'canonical_tree="$physical_parent/reproducibility-source"',
            'test ! -e "$canonical_tree"',
            'mv "$source_tree" "$canonical_tree"',
            'restore_tree() { cd "$physical_parent" && mv "$canonical_tree" "$source_tree"; }',
            "trap restore_tree EXIT",
            'cd "$canonical_tree"',
            "cmake --preset windows-shipping",
            "cmake --build --preset windows-shipping --config MinSizeRel",
            "\nrestore_tree\n",
            "trap - EXIT",
        )
        for fragment in required:
            if run.count(fragment) != 1:
                errors.append(f"{REPRODUCIBILITY_JOB} {tree!r} build is missing {fragment!r}")
        if all(fragment in run for fragment in (
            'mv "$source_tree" "$canonical_tree"', "trap restore_tree EXIT",
            'cd "$canonical_tree"', "cmake --preset windows-shipping", "\nrestore_tree\n", "trap - EXIT",
        )) and not (
            run.index('mv "$source_tree" "$canonical_tree"')
            < run.index("trap restore_tree EXIT")
            < run.index('cd "$canonical_tree"')
            < run.index("cmake --preset windows-shipping")
            < run.index("\nrestore_tree\n")
            < run.index("trap - EXIT")
        ):
            errors.append(f"{REPRODUCIBILITY_JOB} {tree!r} build does not restore the canonical path in order")
        install = re.search(
            r'(?m)^cmake --install build/windows-shipping --config MinSizeRel --prefix '
            r'(?:(?:"\$physical_parent/([^"\r\n]+)")|(\S+))$',
            run,
        )
        if install is None:
            errors.append(f"{REPRODUCIBILITY_JOB} {tree!r} build does not install the Shipping tree")
        else:
            if install.group(1) is not None:
                stages.append(install.group(1))
            else:
                stages.append(os.path.normpath(os.path.join(tree, install.group(2))).replace("\\", "/"))
    if len(stages) == 2 and len(set(stages)) != 2:
        errors.append(f"{REPRODUCIBILITY_JOB} stages both trees to the same prefix")

    compares = [step for step in steps if REPRODUCIBILITY_TOOL in str(step.get("run", ""))]
    if len(compares) != 1:
        errors.append(f"{REPRODUCIBILITY_JOB} must compare the trees in exactly one step")
    else:
        run = str(compares[0].get("run", ""))
        if "set -euo pipefail" not in run or "working-directory" in compares[0]:
            errors.append(f"{REPRODUCIBILITY_JOB} compare step is not errexit at the workspace root")
        manifests = re.findall(rf"{re.escape(REPRODUCIBILITY_TOOL)} manifest (\S+) --output (\S+)", run)
        if len(stages) == 2 and sorted(root for root, _ in manifests) != sorted(stages):
            errors.append(f"{REPRODUCIBILITY_JOB} does not write a manifest of each staged tree")
        compare = re.search(rf"(?m)^python \S*{re.escape(REPRODUCIBILITY_DIAGNOSTICS)}\s", run)
        comparison_manifests = re.findall(r"--(first|second)-manifest (\S+)", run)
        if (compare is None or sorted(side for side, _ in comparison_manifests) != ["first", "second"]
                or sorted(path for _, path in comparison_manifests) != sorted(output for _, output in manifests)):
            errors.append(f"{REPRODUCIBILITY_JOB} does not compare the two manifests")
        if re.search(r"\|\|\s*(true|:)\b|\bset \+e\b", run):
            errors.append(f"{REPRODUCIBILITY_JOB} compare step suppresses a failure")

    for step in steps:
        name = step.get("name", step.get("uses", "?"))
        if "continue-on-error" in step:
            errors.append(f"{REPRODUCIBILITY_JOB} step {name!r} declares continue-on-error")
        is_upload = str(step.get("uses", "")).startswith("actions/upload-artifact@")
        if "if" in step and not (is_upload and step["if"] == "always()"):
            errors.append(f"{REPRODUCIBILITY_JOB} step {name!r} is conditional")
    uploads = [step for step in steps if str(step.get("uses", "")).startswith("actions/upload-artifact@")]
    if len(uploads) != 1 or uploads[0].get("if") != "always()" or (uploads[0].get("with") or {}).get(
        "if-no-files-found"
    ) != "error":
        errors.append(f"{REPRODUCIBILITY_JOB} must upload its evidence once, always, failing on no files")
    return errors


EXPERIMENTAL_MODULE_JOB = "experimental-module-lifecycle"
EXPERIMENTAL_MODULE_LABEL = "experimental-modules"
EXPERIMENTAL_MODULE_EXCLUDE = "--label-exclude '^experimental-modules$'"
EXPERIMENTAL_MODULE_TEST_PREFIX = "ExperimentalModuleLifecycle_"
STABLE_PROFILE_LABELS = frozenset({"stable-v1", "module-profile"})
# Prototype lifecycle tests carry only these labels. A generic lane label such
# as "integration" or "linux" would pull a failing prototype into a label-selected
# required command (for example CI-110's `ctest -L integration`).
EXPERIMENTAL_MODULE_ALLOWED_LABELS = frozenset({EXPERIMENTAL_MODULE_LABEL, "prototype"})
# Lanes whose "Run Tests" step runs the whole configured Linux CTest inventory.
# Each must exclude the prototype label so a failing experimental module cannot
# turn them red.
FULL_CTEST_LINUX_LANES = (
    (".github/workflows/build.yml", "build-linux-gcc"),
    (".github/workflows/build.yml", "build-linux-clang"),
    (".github/workflows/release.yml", "build-linux"),
)


def _job_run_commands(job: dict) -> list[str]:
    return [step["run"] for step in job.get("steps") or [] if isinstance(step, dict) and isinstance(step.get("run"), str)]


def experimental_module_lifecycle_errors(workflows: dict[str, dict], tests_cmake: str) -> list[str]:
    """RDY-015: prototype lifecycle tests stay advisory, excluded, and never stable-labeled."""

    errors: list[str] = []
    build = workflows[".github/workflows/build.yml"]
    jobs = build.get("jobs") if isinstance(build, dict) else None
    if not isinstance(jobs, dict):
        return ["build workflow has no jobs mapping"]

    lane = jobs.get(EXPERIMENTAL_MODULE_JOB)
    if not isinstance(lane, dict):
        errors.append(f"{EXPERIMENTAL_MODULE_JOB} job is missing")
    else:
        if lane.get("continue-on-error") is not True:
            errors.append(f"{EXPERIMENTAL_MODULE_JOB} does not declare job-level continue-on-error: true")
        if "advisory" not in str(lane.get("name") or ""):
            errors.append(f"{EXPERIMENTAL_MODULE_JOB} display name does not say advisory")
        runs = _job_run_commands(lane)
        if not any(
            "ctest" in run and f"-L '^{EXPERIMENTAL_MODULE_LABEL}$'" in run and "--output-junit" in run
            for run in runs
        ):
            errors.append(f"{EXPERIMENTAL_MODULE_JOB} does not run the {EXPERIMENTAL_MODULE_LABEL} label with JUnit")
        if any(EXPERIMENTAL_MODULE_EXCLUDE in run or "-LE" in run for run in runs):
            errors.append(f"{EXPERIMENTAL_MODULE_JOB} excludes the tests it exists to run")
        uploads = [
            step
            for step in lane.get("steps") or []
            if isinstance(step, dict) and str(step.get("uses") or "").startswith("actions/upload-artifact@")
        ]
        if not any(
            step.get("if") == "always()" and "experimental-module-lifecycle-junit.xml" in str(step.get("with"))
            for step in uploads
        ):
            errors.append(f"{EXPERIMENTAL_MODULE_JOB} does not publish its JUnit on failure (if: always())")

    gate = jobs.get("required-ci-gate")
    if not isinstance(gate, dict):
        errors.append("required-ci-gate job is missing")
    else:
        if EXPERIMENTAL_MODULE_JOB in (gate.get("needs") or []):
            errors.append(f"{EXPERIMENTAL_MODULE_JOB} is a required-ci-gate dependency")
        for step in gate.get("steps") or []:
            env = step.get("env") if isinstance(step, dict) else None
            inventory = env.get("EXPECTED_REQUIRED_JOBS_JSON") if isinstance(env, dict) else None
            if isinstance(inventory, str) and EXPERIMENTAL_MODULE_JOB in json.loads(inventory):
                errors.append(f"{EXPERIMENTAL_MODULE_JOB} is in EXPECTED_REQUIRED_JOBS_JSON")
    for key, job in jobs.items():
        if key != EXPERIMENTAL_MODULE_JOB and isinstance(job, dict):
            needs = job.get("needs") or []
            if EXPERIMENTAL_MODULE_JOB in ([needs] if isinstance(needs, str) else needs):
                errors.append(f"{key} depends on the advisory {EXPERIMENTAL_MODULE_JOB} job")

    for workflow_path, job_key in FULL_CTEST_LINUX_LANES:
        document = workflows.get(workflow_path) or {}
        job = (document.get("jobs") or {}).get(job_key)
        if not isinstance(job, dict):
            errors.append(f"{workflow_path}: full-ctest Linux lane {job_key} is missing")
            continue
        full_runs = [
            step["run"]
            for step in job.get("steps") or []
            if isinstance(step, dict)
            and step.get("name") == "Run Tests"
            and isinstance(step.get("run"), str)
            and "ctest" in step["run"]
        ]
        if not full_runs:
            errors.append(f"{workflow_path}: {job_key} no longer runs the full CTest inventory")
        for run in full_runs:
            if EXPERIMENTAL_MODULE_EXCLUDE not in run:
                errors.append(f"{workflow_path}: {job_key} full ctest run does not exclude {EXPERIMENTAL_MODULE_LABEL}")

    names, policies = parse_cmake(tests_cmake)
    experimental_names = [name for name in names if name.startswith(EXPERIMENTAL_MODULE_TEST_PREFIX)]
    if not experimental_names:
        errors.append(f"Tests/CMakeLists.txt registers no {EXPERIMENTAL_MODULE_TEST_PREFIX}* test")
    for name, policy in policies.items():
        labels = {label for value in policy.labels for label in value.split(";") if label}
        if EXPERIMENTAL_MODULE_LABEL in labels:
            if not name.startswith(EXPERIMENTAL_MODULE_TEST_PREFIX):
                errors.append(f"{name} carries the {EXPERIMENTAL_MODULE_LABEL} label reserved for RDY-015")
            promoted = sorted(labels & STABLE_PROFILE_LABELS)
            if promoted:
                errors.append(f"{name} combines {EXPERIMENTAL_MODULE_LABEL} with stable label(s) {promoted}")
        elif name.startswith(EXPERIMENTAL_MODULE_TEST_PREFIX):
            errors.append(f"{name} does not carry the {EXPERIMENTAL_MODULE_LABEL} label")
        if name.startswith(EXPERIMENTAL_MODULE_TEST_PREFIX):
            generic = sorted(labels - EXPERIMENTAL_MODULE_ALLOWED_LABELS - STABLE_PROFILE_LABELS)
            if generic:
                errors.append(f"{name} carries generic lane label(s) {generic} outside the prototype label set")
        if name.startswith(EXPERIMENTAL_MODULE_TEST_PREFIX) and labels & STABLE_PROFILE_LABELS:
            if EXPERIMENTAL_MODULE_LABEL not in labels:
                errors.append(f"{name} is an experimental module test with a stable profile label")
    return errors


GOLDEN_LINUX_JOB = "golden-linux"
GOLDEN_LINUX_TESTS = {"SparkOpenGLGoldenTests": "opengl-golden", "VulkanGoldenTests": "vulkan-golden"}
GOLDEN_LINUX_LABEL_SELECTOR = "-L '^(opengl-golden|vulkan-golden)$'"
GOLDEN_LINUX_EXCLUDE = "--exclude-regex '^(SparkOpenGLGoldenTests|VulkanGoldenTests)$'"
GOLDEN_MANIFEST = REPO_ROOT / "Tests" / "GoldenImages" / "manifest.json"
# golden-linux stays advisory until its first hosted pass (CI-110 lane spec).
# Promotion is one deliberate change: flip this to True and add the job to the
# required-ci-gate needs, EXPECTED_REQUIRED_JOBS_JSON and REQUIRED_CI_JOBS.
GOLDEN_LINUX_REQUIRED = False


def golden_linux_errors(document: dict, tests_cmake: str, manifest: dict) -> list[str]:
    """CI-110: exactly one Mesa-pinned lane compares the Linux golden baselines.

    The lane runs unconditionally on every build.yml trigger. Its gate
    membership must match GOLDEN_LINUX_REQUIRED, so it cannot become required
    (or stop being required) by accident.
    """

    jobs = document.get("jobs")
    if not isinstance(jobs, dict):
        return ["workflow has no jobs mapping"]
    errors: list[str] = []
    lane = jobs.get(GOLDEN_LINUX_JOB)
    if not isinstance(lane, dict):
        errors.append(f"{GOLDEN_LINUX_JOB} job is missing")
    else:
        if lane.get("runs-on") != "ubuntu-24.04":
            errors.append(f"{GOLDEN_LINUX_JOB} does not run on ubuntu-24.04, the row the baselines were reviewed on")
        for field in ("if", "continue-on-error", "strategy"):
            if field in lane:
                errors.append(f"{GOLDEN_LINUX_JOB} declares job-level {field}")
        pin = str((lane.get("env") or {}).get("SPARK_GOLDEN_MESA_VERSION") or "")
        reviewed = {
            entry.get("reviewer", "")
            for entry in manifest.get("entries", [])
            if entry.get("backendRow") == "opengl-llvmpipe"
        }
        if not pin or not reviewed or not all(pin in reviewer for reviewer in reviewed):
            errors.append(
                f"{GOLDEN_LINUX_JOB} SPARK_GOLDEN_MESA_VERSION {pin!r} is not the Mesa build every "
                "opengl-llvmpipe manifest entry was reviewed on"
            )
        steps = [step for step in lane.get("steps") or [] if isinstance(step, dict)]
        runs = [str(step.get("run", "")) for step in steps]
        mesa_checks = [
            run for run in runs if "dpkg-query -W -f='${Version}'" in run and "$SPARK_GOLDEN_MESA_VERSION" in run
        ]
        if len(mesa_checks) != 1 or not all(
            package in mesa_checks[0] and "exit 1" in mesa_checks[0]
            for package in ("libgl1-mesa-dri", "mesa-vulkan-drivers")
        ):
            errors.append(f"{GOLDEN_LINUX_JOB} does not fail on a Mesa build other than the reviewed one")
        if not any("grep -Fq 'EGL found' cmake-configure.log" in run for run in runs):
            errors.append(f"{GOLDEN_LINUX_JOB} does not require the headless EGL path it renders through")
        compares = [run for run in runs if GOLDEN_LINUX_LABEL_SELECTOR in run and "--output-junit" in run]
        if len(compares) != 1:
            errors.append(f"{GOLDEN_LINUX_JOB} must compare the goldens in exactly one ctest step with JUnit")
        else:
            for fragment in (GOLDEN_LINUX_LABEL_SELECTOR, "--no-tests=error", "--output-junit", "set -euo pipefail"):
                if fragment not in compares[0]:
                    errors.append(f"{GOLDEN_LINUX_JOB} golden comparison is missing {fragment!r}")
        registration = [run for run in runs if "--show-only=json-v1" in run and GOLDEN_LINUX_LABEL_SELECTOR in run]
        if len(registration) != 1 or not all(name in registration[0] for name in GOLDEN_LINUX_TESTS):
            errors.append(f"{GOLDEN_LINUX_JOB} does not assert that every golden CTest entry is registered")
        mesa_index = next((i for i, run in enumerate(runs) if run in mesa_checks), None)
        compare_index = next((i for i, run in enumerate(runs) if run in compares), None)
        if mesa_index is None or compare_index is None or mesa_index > compare_index:
            errors.append(f"{GOLDEN_LINUX_JOB} must check the Mesa pin before comparing")
        for step in steps:
            name = step.get("name", step.get("uses", "?"))
            if "continue-on-error" in step:
                errors.append(f"{GOLDEN_LINUX_JOB} step {name!r} declares continue-on-error")
            is_upload = str(step.get("uses", "")).startswith("actions/upload-artifact@")
            if "if" in step and not (is_upload and step["if"] == "always()"):
                errors.append(f"{GOLDEN_LINUX_JOB} step {name!r} is conditional")
        uploads = [step for step in steps if str(step.get("uses", "")).startswith("actions/upload-artifact@")]
        if not any(
            step.get("if") == "always()"
            and "golden-junit.xml" in str((step.get("with") or {}).get("path"))
            and "Tests/Output/" in str((step.get("with") or {}).get("path"))
            for step in uploads
        ):
            errors.append(f"{GOLDEN_LINUX_JOB} does not publish its JUnit and diffs on failure (if: always())")

    gate = jobs.get("required-ci-gate")
    if not isinstance(gate, dict):
        errors.append("required-ci-gate job is missing")
    else:
        in_needs = GOLDEN_LINUX_JOB in (gate.get("needs") or [])
        inventories = [
            step["env"]["EXPECTED_REQUIRED_JOBS_JSON"]
            for step in gate.get("steps") or []
            if isinstance(step, dict)
            and isinstance(step.get("env"), dict)
            and isinstance(step["env"].get("EXPECTED_REQUIRED_JOBS_JSON"), str)
        ]
        in_inventory = any(GOLDEN_LINUX_JOB in json.loads(inventory) for inventory in inventories)
        if GOLDEN_LINUX_REQUIRED:
            if not in_needs:
                errors.append(f"{GOLDEN_LINUX_JOB} is not a required-ci-gate dependency")
            if not in_inventory:
                errors.append(f"{GOLDEN_LINUX_JOB} is not in EXPECTED_REQUIRED_JOBS_JSON")
        else:
            if in_needs:
                errors.append(
                    f"{GOLDEN_LINUX_JOB} is a required-ci-gate dependency before its first hosted pass"
                )
            if in_inventory:
                errors.append(f"{GOLDEN_LINUX_JOB} is in EXPECTED_REQUIRED_JOBS_JSON before its first hosted pass")
    if not GOLDEN_LINUX_REQUIRED:
        for key, job in jobs.items():
            if key != GOLDEN_LINUX_JOB and isinstance(job, dict):
                needs = job.get("needs") or []
                if GOLDEN_LINUX_JOB in ([needs] if isinstance(needs, str) else needs):
                    errors.append(f"{key} depends on the advisory {GOLDEN_LINUX_JOB} job")

    for job_key in ("build-linux-gcc", "build-linux-clang"):
        job = jobs.get(job_key)
        full_runs = [
            step["run"]
            for step in (job or {}).get("steps") or []
            if isinstance(step, dict) and step.get("name") == "Run Tests" and "ctest" in str(step.get("run"))
        ]
        if not full_runs:
            errors.append(f"{job_key} has no full ctest run")
        elif GOLDEN_LINUX_REQUIRED and any(GOLDEN_LINUX_EXCLUDE not in run for run in full_runs):
            errors.append(f"{job_key} full ctest run does not exclude the golden CTest entries")
        elif not GOLDEN_LINUX_REQUIRED and any(GOLDEN_LINUX_EXCLUDE in run for run in full_runs):
            # Until golden-linux is required, the required lanes keep the only required comparison.
            errors.append(
                f"{job_key} full ctest run excludes the golden CTest entries while {GOLDEN_LINUX_JOB} is advisory"
            )

    names, policies = parse_cmake(tests_cmake)
    for name, label in GOLDEN_LINUX_TESTS.items():
        policy = policies.get(name)
        labels = {part for value in (policy.labels if policy else []) for part in value.split(";") if part}
        if name not in names or label not in labels:
            errors.append(f"Tests/CMakeLists.txt does not register {name} with the {label} label")
    return errors


MACOS_SHIPPING_JOB = "build-macos-shipping"


def macos_shipping_leg_errors(document: dict) -> list[str]:
    """PLT-220: an advisory lane builds the macos-shipping preset and checks the staged engine's minimum OS."""

    jobs = document.get("jobs")
    if not isinstance(jobs, dict):
        return ["workflow has no jobs mapping"]
    job = jobs.get(MACOS_SHIPPING_JOB)
    if not isinstance(job, dict):
        return [f"{MACOS_SHIPPING_JOB} job is missing"]
    errors: list[str] = []
    runs = "\n".join(str(step.get("run", "")) for step in job.get("steps") or [] if isinstance(step, dict))
    for fragment in ("cmake --preset macos-shipping", "cmake --build --preset macos-shipping"):
        if fragment not in runs:
            errors.append(f"{MACOS_SHIPPING_JOB} does not run {fragment!r}")
    if not re.search(r"check_macos_min_version\.py --binary \S*bin/SparkEngine\b", runs):
        errors.append(f"{MACOS_SHIPPING_JOB} does not check the staged engine's minimum macOS version")
    if job.get("continue-on-error") is not True:
        errors.append(f"{MACOS_SHIPPING_JOB} does not declare job-level continue-on-error: true")
    gate = jobs.get("required-ci-gate")
    if isinstance(gate, dict) and MACOS_SHIPPING_JOB in (gate.get("needs") or []):
        errors.append(f"{MACOS_SHIPPING_JOB} is a required-ci-gate dependency before a hosted pass")
    return errors


RELEASE_LINUX_JOB = "build-linux"
RELEASE_LINUX_GOLDEN_PREFIXES = ("OpenGLGolden_", "VulkanGolden_RHI230_")


def release_linux_golden_errors(document: dict) -> list[str]:
    """release.yml build-linux leaves the golden comparisons to build.yml's lanes.

    Its runner resolves an unpinned Mesa, so both the golden CTest entries and the
    raw SparkTests golden families must be excluded there. The Vulkan validation
    tests it still runs require the validation layer, so it must be installed.
    """

    job = (document.get("jobs") or {}).get(RELEASE_LINUX_JOB)
    if not isinstance(job, dict):
        return [f"release.yml {RELEASE_LINUX_JOB} job is missing"]
    errors: list[str] = []
    steps = [step for step in job.get("steps") or [] if isinstance(step, dict)]
    installs = [str(step.get("run")) for step in steps if step.get("name") == "Install dependencies"]
    if not any(re.search(r"\bvulkan-validationlayers\b", run) for run in installs):
        errors.append(f"release.yml {RELEASE_LINUX_JOB} does not install vulkan-validationlayers")
    runs = [str(step.get("run")) for step in steps if step.get("name") == "Run Tests"]
    ctest_lines = [line for run in runs for line in run.splitlines() if re.match(r"\s*ctest\b", line)]
    if not ctest_lines or any(GOLDEN_LINUX_EXCLUDE not in line for line in ctest_lines):
        errors.append(f"release.yml {RELEASE_LINUX_JOB} ctest run does not exclude the golden CTest entries")
    for line in (line for run in runs for line in run.splitlines() if "./bin/SparkTests" in line):
        match = re.search(r"SPARK_TEST_EXCLUDE=(\S+)\s+\./bin/SparkTests", line)
        excluded = set(match.group(1).split(",")) if match else set()
        if not excluded.issuperset(RELEASE_LINUX_GOLDEN_PREFIXES):
            errors.append(f"release.yml {RELEASE_LINUX_JOB} raw SparkTests run does not exclude the golden families")
    return errors


def format_filter_suffixes(script: str) -> set[str]:
    """Return the file suffixes routed to clang-format by check-format-changed.sh's case arm."""

    arms = re.findall(r"(?m)^\s+((?:\*\.[A-Za-z0-9]+\|?)+)\)\s*$", script)
    if len(arms) != 1:
        raise AssertionError(f"check-format must have exactly one source-suffix case arm, found {arms}")
    return {"." + part.split(".", 1)[1] for part in arms[0].split("|") if part}


DOCS_HEALTH_JOB = "docs-health"
SITE_DATA_WORKFLOW = REPO_ROOT / ".github" / "workflows" / "site-data.yml"
# DOC-410: each command whose failure must make docs-health (and so the Required
# CI Gate) red, mapped to the step that runs it.
DOCS_HEALTH_COMMANDS = (
    ("Generate and validate exact-commit API documentation", "bash docs/generate-api-docs.sh generate"),
    ("Generate and validate exact-commit API documentation", "python3 tools/docs_contract.py validate"),
    ("Generate and validate exact-commit API documentation", "python3 tools/site-data/validate_docs_links.py"),
    ("Run hostile documentation contract tests", "python3 Tests/Tools/test_docs_health.py"),
    ("Run hostile documentation contract tests", "python3 tools/site-data/validate.py --docs"),
    ("Prove isolated deterministic currentness and clean checkout", "bash docs/update-all-docs.sh check"),
    ("Prove isolated deterministic currentness and clean checkout", 'test "$before" = "$after"'),
)


def docs_health_gate_errors(build: dict, site_data: dict) -> list[str]:
    """Require docs-health to be one fail-closed Required CI Gate dependency in build.yml.

    A stale generator, a missing result or a broken link must block a merge, so the
    job lives in the workflow whose push concurrency never cancels a SHA, is listed
    in the gate's needs and expected inventory, and every checking command runs
    under errexit with no bypass. A second copy in site-data.yml would let the two
    drift, so it is rejected.
    """

    errors: list[str] = []
    jobs = build.get("jobs") if isinstance(build.get("jobs"), dict) else {}
    site_jobs = site_data.get("jobs") if isinstance(site_data.get("jobs"), dict) else {}
    if DOCS_HEALTH_JOB in site_jobs:
        errors.append(f"{DOCS_HEALTH_JOB} must not be duplicated in site-data.yml")
    job = jobs.get(DOCS_HEALTH_JOB)
    if not isinstance(job, dict):
        return errors + [f"{DOCS_HEALTH_JOB} is missing from build.yml"]
    for key in ("continue-on-error", "if"):
        if key in job:
            errors.append(f"{DOCS_HEALTH_JOB} declares job-level {key}")
    gate = jobs.get("required-ci-gate") if isinstance(jobs.get("required-ci-gate"), dict) else {}
    if DOCS_HEALTH_JOB not in job_needs(gate):
        errors.append(f"required-ci-gate does not need {DOCS_HEALTH_JOB}")
    inventories = [
        step["env"].get("EXPECTED_REQUIRED_JOBS_JSON")
        for step in gate.get("steps", []) if isinstance(step, dict) and isinstance(step.get("env"), dict)
    ]
    inventories = [value for value in inventories if isinstance(value, str)]
    if len(inventories) != 1 or DOCS_HEALTH_JOB not in json.loads(inventories[0]):
        errors.append(f"{DOCS_HEALTH_JOB} is not in EXPECTED_REQUIRED_JOBS_JSON")
    steps = {step.get("name"): step for step in job.get("steps", []) if isinstance(step, dict)}
    for step_name, command in DOCS_HEALTH_COMMANDS:
        step = steps.get(step_name)
        lines = normalized_run_lines(step.get("run")) if isinstance(step, dict) else None
        if not lines:
            errors.append(f"{DOCS_HEALTH_JOB} step {step_name!r} is missing")
            continue
        if not any(command in line for line in lines):
            errors.append(f"{DOCS_HEALTH_JOB} step {step_name!r} does not run {command}")
        if lines[0] != "set -euo pipefail":
            errors.append(f"{DOCS_HEALTH_JOB} step {step_name!r} must start with 'set -euo pipefail'")
        for key in ("continue-on-error", "if", "shell"):
            if key in step:
                errors.append(f"{DOCS_HEALTH_JOB} step {step_name!r} declares {key}")
        for line in lines:
            if FAILURE_SUPPRESSION.search(line) or re.search(r"\bset\s+\+\w*e", line):
                errors.append(f"{DOCS_HEALTH_JOB} step {step_name!r} suppresses a failure: {line}")
    return sorted(set(errors))


def check_format_gate_errors(document: dict, script: str) -> list[str]:
    """check-format must run the tested script fail-closed, and validate-ci-tools must test it.

    The script is the only place the format gate's logic lives, so the job step
    must invoke exactly that script with no step condition, no continue-on-error,
    and an errexit shell, and the script itself must start under errexit.
    """

    errors: list[str] = []
    jobs = document.get("jobs")
    if not isinstance(jobs, dict):
        return ["workflow has no jobs mapping"]
    for job_id, step_name, command in (
        ("check-format", "Check formatting", CHECK_FORMAT_COMMAND),
        ("validate-ci-tools", "Test check-format controlled failures", CHECK_FORMAT_TEST_COMMAND),
    ):
        job = jobs.get(job_id)
        if not isinstance(job, dict):
            errors.append(f"{job_id} job is missing")
            continue
        for field in ("if", "continue-on-error"):
            if field in job:
                errors.append(f"{job_id} declares job-level {field}")
        steps = [step for step in job.get("steps") or [] if isinstance(step, dict) and step.get("name") == step_name]
        if len(steps) != 1:
            errors.append(f"{job_id} has {len(steps)} {step_name!r} steps")
            continue
        step = steps[0]
        if step.get("run") != command:
            errors.append(f"{job_id}/{step_name} must run exactly {command!r}, found {str(step.get('run'))[:80]!r}")
        for field in ("if", "continue-on-error"):
            if field in step:
                errors.append(f"{job_id}/{step_name} declares {field}")
        shell_sources = (
            ("step", step.get("shell")),
            ("job defaults.run.shell", ((job.get("defaults") or {}).get("run") or {}).get("shell")),
            ("workflow defaults.run.shell", ((document.get("defaults") or {}).get("run") or {}).get("shell")),
        )
        for origin, shell in shell_sources:
            if shell is not None and not shell_is_errexit(shell):
                errors.append(f"{job_id}/{step_name} {origin} uses shell {shell!r} without errexit")
    format_step = next(
        (
            step
            for step in (jobs.get("check-format") or {}).get("steps") or []
            if isinstance(step, dict) and step.get("name") == "Check formatting"
        ),
        {},
    )
    if "FORMAT_BASE_SHA" not in (format_step.get("env") or {}):
        errors.append("check-format/Check formatting no longer passes FORMAT_BASE_SHA to the script")
    code = [line.strip() for line in script.splitlines() if line.strip() and not line.strip().startswith("#")]
    if not code or code[0] != "set -euo pipefail":
        errors.append("check-format-changed.sh must start with 'set -euo pipefail'")
    if len(re.findall(r"(?m)^\s*exit\s+0\b", script)) != 1:
        errors.append("check-format-changed.sh may exit 0 only for an empty source selection")
    if re.search(r"\|\|\s*(?:exit\s+0|:)", script):
        errors.append("check-format-changed.sh suppresses a failure")
    return errors


# Hosted PR-lane jobs that the readiness work items name. Every one is advisory until an exact-commit run
# qualifies it, stays outside required-ci-gate, never uses an experimental Shipping preset (the ownership gate
# in tools/site-data/workflow_ownership.py would reject it) and may not hide a failure. Each entry carries the
# command fragments the lane must keep, so a dropped step or selector fails here instead of shrinking the
# evidence, and the CTest names that must stay registered in Tests/CMakeLists.txt.
ADVISORY_CI_LANES = {
    "persistence-integration": {
        "runs-on": "${{ matrix.os }}",
        "fragments": ("-L '^persistence$'", "--no-tests=error", "ubuntu-24.04", "windows-2022",
                      "linux-gcc-release", "windows-release"),
        "tests": (),
    },
    "package-consumer-linux": {
        "runs-on": "ubuntu-24.04",
        "fragments": ("-DSPARK_ENABLE_PACKAGE_CONSUMER_TESTS=ON", "--no-tests=error",
                      "PackageConsumer_|CLI_ClaimsMatchBehavior|GamePackager_"),
        "tests": ("PackageConsumer_LinuxInstalledSDK", "PackageConsumer_SourceTreeBoundaryDetection",
                  "CLI_ClaimsMatchBehavior"),
    },
    "package-consumer-windows": {
        "runs-on": "windows-2022",
        "fragments": ("--preset windows-release", "^SDKConsumer_InstalledEmptyProjectTemplate$",
                      "--no-tests=error"),
        "tests": ("SDKConsumer_InstalledEmptyProjectTemplate",),
    },
    "scripting-integration": {
        "runs-on": "ubuntu-24.04",
        "fragments": ("-DENABLE_ANGELSCRIPT=ON", "-L '^scripting-integration$'", "--no-tests=error"),
        "tests": ("ScriptBindingsReal", "ScriptHotReloadReal", "VisualScriptRuntimePackagedLoop"),
    },
    "prototype-module-kit": {
        "runs-on": "ubuntu-24.04",
        "fragments": ("-L '^prototype-module-kit$'", "--no-tests=error"),
        "tests": ("PrototypeModuleKit_Helpers",),
    },
    "module-FPS-package-windows": {
        "runs-on": "windows-2022",
        "fragments": ("--preset windows-shipping", "-DBUILD_TESTS=ON", "ENABLE_VULKAN:BOOL=OFF",
                      "PEImportClosure_Contract", "FPSPackage_InstalledRuntime",
                      "WindowsCertification_PackageDependencyClosure", "len(names) != 3",
                      "FPSPackage|FPSHeadlessPackage|FPSPublicSDK", "--no-tests=error"),
        "tests": ("PEImportClosure_Contract", "FPSPackage_InstalledRuntime",
                  "WindowsCertification_PackageDependencyClosure", "FPSHeadlessPackage_NullRHISaveReload",
                  "FPSPublicSDK_InstalledConsumers"),
    },
    "module-FPS-singleplayer": {
        "runs-on": "windows-2022",
        "fragments": ("--preset windows-release", "--config Release", "^FPSSinglePlayerSlice_InstalledArenaLoop$",
                      "--no-tests=error"),
        "tests": ("FPSSinglePlayerSlice_InstalledArenaLoop",),
    },
    "module-FPS-multiplayer": {
        "runs-on": "ubuntu-24.04",
        "fragments": ("SparkFPSLANLoopbackPeer", "^FPSLANTwoClientConvergence$",
                      "SPARK_TEST_NAME_PREFIX=FPSMultiplayerProduction_", "^NetworkSecurity_Transport_",
                      "--no-tests=error"),
        "tests": ("FPSLANTwoClientConvergence", "NetworkSecurity_"),
    },
    "module-MMO-integration": {
        "runs-on": "ubuntu-24.04",
        "fragments": ("SparkMMOSessionGatePeer", "^MMOIntegratedWorld_TwoClientSessionGate$",
                      "SPARK_TEST_NAME_PREFIX=MMOWorld_ SPARK_TEST_EXPECT_COUNT=2",
                      "SPARK_TEST_NAME_PREFIX=MMOPersistence_ SPARK_TEST_EXPECT_COUNT=22", "--warn-is-error",
                      "--no-tests=error"),
        "tests": ("MMOIntegratedWorld_TwoClientSessionGate",),
    },
    "module-ARPG": {
        "runs-on": "windows-2022",
        "fragments": ("-DSPARK_ENABLE_MODULE_PACKAGE_RUNS=ON", "SparkGameARPG",
                      "^ARPGDungeonPackage_ClearAndRestart$", "--no-tests=error"),
        "tests": (),
        "module-run": "ARPGDungeonPackage_ClearAndRestart",
    },
    "module-Platformer": {
        "runs-on": "windows-2022",
        "fragments": ("-DSPARK_ENABLE_MODULE_PACKAGE_RUNS=ON", "SparkGamePlatformer",
                      "^PlatformerCompletionPackage_Level0ThreeMinutes$", "--no-tests=error"),
        "tests": (),
        "module-run": "PlatformerCompletionPackage_Level0ThreeMinutes",
    },
    "module-RPG": {
        "runs-on": "windows-2022",
        "fragments": ("-DSPARK_ENABLE_MODULE_PACKAGE_RUNS=ON", "SparkGameRPG",
                      "^RPGQuestSlicePackage_WolfHuntRestart$", "--no-tests=error"),
        "tests": (),
        "module-run": "RPGQuestSlicePackage_WolfHuntRestart",
    },
    "module-RTS": {
        "runs-on": "windows-2022",
        "fragments": ("-DSPARK_ENABLE_MODULE_PACKAGE_RUNS=ON", "SparkGameRTS",
                      "^RTSSkirmishPackage_DeterministicVictory$", "--no-tests=error"),
        "tests": (),
        "module-run": "RTSSkirmishPackage_DeterministicVictory",
    },
    "module-Racing": {
        "runs-on": "windows-2022",
        "fragments": ("-DSPARK_ENABLE_MODULE_PACKAGE_RUNS=ON", "SparkGameRacing",
                      "^RacingCompleteRacePackage_Circuit$", "--no-tests=error"),
        "tests": (),
        "module-run": "RacingCompleteRacePackage_Circuit",
    },
    "module-OpenWorld": {
        "runs-on": "windows-2022",
        "fragments": ("-DSPARK_ENABLE_MODULE_PACKAGE_RUNS=ON", "SparkGameOpenWorld", "-R '^OpenWorld'",
                      "--no-tests=error"),
        "tests": ("OpenWorldPersistence",),
    },
    "terrafront-migration": {
        "runs-on": "ubuntu-24.04",
        "fragments": ("-R TerrafrontMigration", "--no-tests=error"),
        "tests": ("TerrafrontMigration_Reservation", "TerrafrontMigration_Participant"),
    },
    "terrafront-recovery": {
        "runs-on": "ubuntu-24.04",
        "fragments": ("^(TerrafrontMigration_|TF120_|TerrafrontRestart_)",
                      "-DSPARK_ENABLE_TERRAFRONT_MULTICLIENT_TESTS=ON", "--no-tests=error"),
        "tests": ("TF120_Residency", "TF120_SharedRoot", "TerrafrontRestart_"),
    },
    # SEC-100 c3: kept out of the blocking security-runtime job until a hosted run proves the
    # ENABLE_NETWORKING=OFF + BUILD_TESTS=ON configure.
    "networking-disabled-contract": {
        "runs-on": "ubuntu-24.04",
        "fragments": ("cmake -S . -B build/networking-off", "-DBUILD_TESTS=ON -DENABLE_NETWORKING=OFF",
                      "--target SparkNetworkingDisabledCompileContract",
                      "-R '^SparkNetworkingDisabledCompileContract$'", "--no-tests=error"),
        "tests": ("SparkNetworkingDisabledCompileContract",),
    },
}
# Used by the jobs that run installed Shipping packages; every other lane must use a non-Shipping preset.
SHIPPING_PRESET_ALLOWED = {"module-FPS-package-windows": "windows-shipping"}


def advisory_selector_names(run: str) -> list[tuple[str, bool]]:
    """Return (name, exact) for each identifier-only ctest -R alternative and SPARK_TEST_NAME_PREFIX value."""

    raw: list[str] = []
    for match in re.finditer(r"""-R\s+(?:'([^']*)'|"([^"]*)"|(\S+))""", run):
        raw.extend(part for part in match.groups() if part)
    selectors: list[tuple[str, bool]] = []
    for pattern in raw:
        for alternative in pattern.split("|"):
            name = alternative.removeprefix("^")
            exact = name.endswith("$")
            name = name.removesuffix("$")
            if re.fullmatch(r"[A-Za-z0-9_]+", name):
                selectors.append((name, exact))
    selectors.extend((name, False) for name in re.findall(r"SPARK_TEST_NAME_PREFIX=([A-Za-z0-9_]+)", run))
    return selectors


def test_selector_corpus(tests_cmake: str) -> tuple[str, set[str]]:
    """CMake text of every Tests CMakeLists (comments removed) and every TEST(name) defined under Tests."""

    cmake = [tests_cmake]
    for path in sorted((REPO_ROOT / "Tests").rglob("CMakeLists.txt")):
        if path != TESTS_CMAKE:
            cmake.append(path.read_text(encoding="utf-8", errors="replace"))
    cmake_text = re.sub(r"(?m)#.*$", "", "\n".join(cmake))
    defined: set[str] = set()
    for path in (REPO_ROOT / "Tests").rglob("*.cpp"):
        defined.update(re.findall(r"(?m)^\s*TEST\((\w+)\)", path.read_text(encoding="utf-8", errors="replace")))
    return cmake_text, defined


def advisory_ci_lane_errors(document: dict, tests_cmake: str) -> list[str]:
    """Check each advisory PR-lane job named in ADVISORY_CI_LANES against its fail-closed contract."""

    jobs = document.get("jobs")
    if not isinstance(jobs, dict):
        return ["workflow has no jobs mapping"]
    gate = jobs.get("required-ci-gate") or {}
    needs = gate.get("needs") or []
    errors: list[str] = []
    module_runs = dict(re.findall(r'"([A-Za-z0-9_]+)\|SparkGame[A-Za-z]+\|[a-z]+\|(\d+)"', tests_cmake))
    # A name (or name prefix) counts only when an add_test(NAME ...) registers it; a mention in a CMake
    # comment or an unrelated string must not satisfy the check.
    registered_cmake = re.sub(r"(?m)#.*$", "", tests_cmake)
    selector_cmake, defined_tests = test_selector_corpus(tests_cmake)
    for job_id, spec in ADVISORY_CI_LANES.items():
        job = jobs.get(job_id)
        if not isinstance(job, dict):
            errors.append(f"{job_id} job is missing")
            continue
        if job.get("runs-on") != spec["runs-on"]:
            errors.append(f"{job_id} must run on {spec['runs-on']}")
        if job.get("continue-on-error") is not True:
            errors.append(f"{job_id} must declare job-level continue-on-error: true")
        if "advisory" not in str(job.get("name") or ""):
            errors.append(f"{job_id} display name does not say advisory")
        if "if" in job:
            errors.append(f"{job_id} declares a job-level if")
        if job_id in needs:
            errors.append(f"{job_id} is a required-ci-gate dependency before a hosted pass")
        timeout = job.get("timeout-minutes")
        if not isinstance(timeout, int) or timeout <= 0:
            errors.append(f"{job_id} has no positive timeout-minutes")
        steps = [step for step in job.get("steps") or [] if isinstance(step, dict)]
        runs = "\n".join(str(step.get("run", "")) for step in steps)
        body = runs + "\n" + json.dumps(job)
        for fragment in spec["fragments"]:
            if fragment not in body:
                errors.append(f"{job_id} is missing {fragment}")
        for step in steps:
            if "continue-on-error" in step:
                errors.append(f"{job_id} step {step.get('name')!r} suppresses failure")
            if re.search(r"\|\|\s*true\b", str(step.get("run", ""))):
                errors.append(f"{job_id} step {step.get('name')!r} suppresses failure")
            run = str(step.get("run", ""))
            if "tee " in run and "pipefail" not in run:
                errors.append(f"{job_id} step {step.get('name')!r} pipes through tee without pipefail")
            if "ctest " in run and "--no-tests=error" not in run:
                errors.append(f"{job_id} step {step.get('name')!r} ctest can pass on an empty selection")
        for preset in re.findall(r"--preset\s+([A-Za-z0-9_-]+)", runs):
            if preset in ("linux-shipping", "macos-shipping"):
                errors.append(f"{job_id} runs experimental Shipping preset {preset}")
            if preset.endswith("shipping") and preset != SHIPPING_PRESET_ALLOWED.get(job_id):
                errors.append(f"{job_id} runs Shipping preset {preset} without ownership")
        for name, exact in advisory_selector_names(runs):
            # add_test(NAME <name>...) (a non-exact selector also matches a name stem such as NAME Prefix_${x}),
            # a "<name>|<module>|..." module package run row, or NAME <stem>${x} where "<rest>" is a listed x.
            cmake_hit = re.search(rf"\bNAME\s+{re.escape(name)}{r'[\s)]' if exact else ''}", selector_cmake) or \
                re.search(rf'"{re.escape(name)}\|', selector_cmake) or \
                any(name.startswith(stem) and f'"{name[len(stem):]}' in selector_cmake
                    for stem in re.findall(r"\bNAME\s+(\w+)\$\{", selector_cmake))
            prefix_hit = any(defined_name == name if exact else defined_name.startswith(name)
                             for defined_name in defined_tests)
            if not cmake_hit and not prefix_hit:
                errors.append(f"{job_id} selects {name}, which no add_test(NAME) or TEST() definition provides")
        for name in spec["tests"]:
            if not re.search(rf"\bNAME\s+{re.escape(name)}", registered_cmake):
                errors.append(f"{job_id} names {name}, which Tests/CMakeLists.txt does not register")
        run_name = spec.get("module-run")
        if run_name:
            registered = module_runs.get(run_name)
            if registered is None:
                errors.append(f"{job_id} names {run_name}, which is not a registered module package run")
            elif isinstance(timeout, int) and timeout * 60 <= int(registered):
                errors.append(f"{job_id} timeout-minutes does not exceed the {registered} s CTest TIMEOUT")
    return errors


class WorkflowFailurePropagationTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.build = BUILD_WORKFLOW.read_text(encoding="utf-8")
        cls.release = RELEASE_WORKFLOW.read_text(encoding="utf-8")
        cls.loc_counter = LOC_COUNTER_WORKFLOW.read_text(encoding="utf-8")
        cls.site_data_publish = SITE_DATA_PUBLISH_WORKFLOW.read_text(encoding="utf-8")
        cls.readme = README.read_text(encoding="utf-8")
        cls.cmake = CMAKE_ROOT.read_text(encoding="utf-8")
        cls.build_imgui = BUILD_IMGUI_CMAKE.read_text(encoding="utf-8")
        cls.template_verifier = TEMPLATE_VERIFIER.read_text(encoding="utf-8")
        cls.template_runtime = TEMPLATE_RUNTIME_HEADER.read_text(encoding="utf-8")
        cls.fps_template = FPS_TEMPLATE_HEADER.read_text(encoding="utf-8")
        cls.tests_cmake = TESTS_CMAKE.read_text(encoding="utf-8")
        cls.test_telemetry_spool = TEST_TELEMETRY_SPOOL.read_text(encoding="utf-8")

    def test_required_workflow_semantics_are_fail_closed(self) -> None:
        self.assertEqual(required_workflow_errors(self.build), [])

    def test_both_required_sde_process_gates_propagate_failures(self) -> None:
        self.assertEqual(sde_cpu_floor_contract_errors(self.build), [])
        self.assertIn('NAME CpuFloor_BelowFloorStartupRefused', self.tests_cmake)
        self.assertIn('LABELS "bld100;cpu-floor;process"', self.tests_cmake)
        for job_name, archive_hash in (
            ("build-windows-vs2022", "74e626ede09b0baa5011fc9e51b58627ea92c3fc0bae5fd7db34b490f335f651"),
            ("build-linux-gcc", "94e97d623fec54385686e1e7ba65ebc9941748c05ee451423948334892bf2b50"),
        ):
            job = yaml_section(self.build, job_name, indent=2)
            test_step = named_step(job, "Refuse a below-floor CPU under Intel SDE")
            install_step = named_step(job, "Install Intel SDE 10.13.1 for CPU-floor process test")
            mutations = {
                "missing test": job.replace(test_step, "", 1),
                "empty selection accepted": job.replace(test_step, test_step.replace("--no-tests=error", "--no-tests=ignore"), 1),
                "hash drift": job.replace(install_step, install_step.replace(archive_hash, "0" * 64), 1),
                "disabled test": job.replace(test_step, test_step.replace("matrix.config == 'Release'", "false"), 1),
            }
            if job_name == "build-windows-vs2022":
                for label, original, changed in (
                    ("extractor failure ignored", "if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }", ""),
                    ("nonstreaming extractor", "python .github/scripts/extract_sde_archive.py", "tar.exe"),
                    ("ambiguous executable search", "Get-ChildItem -LiteralPath $unpacked", "Get-ChildItem -LiteralPath $dest"),
                ):
                    mutations[label] = job.replace(install_step, install_step.replace(original, changed, 1), 1)
            for label, changed_job in mutations.items():
                with self.subTest(job=job_name, mutation=label):
                    self.assertNotEqual(changed_job, job)
                    self.assertTrue(sde_cpu_floor_contract_errors(self.build.replace(job, changed_job, 1)), label)

    def test_todo_count_threshold_failure_is_fail_closed(self) -> None:
        job = yaml_section(self.build, "todo-count", indent=2)
        step = named_step(job, "Count TODO/FIXME/HACK comments")
        threshold_start = step.index('if [ "$count" -gt 20 ]; then')
        threshold_end = step.index("\n          fi", threshold_start)
        threshold = step[threshold_start:threshold_end]

        self.assertIn(
            'echo "::error::TODO/FIXME count ($count) exceeds threshold of 20"',
            threshold,
        )
        self.assertRegex(threshold, r"(?m)^\s+exit 1$")

    def _run_todo_count(self, *, roots: tuple[str, ...], markers: int, failing_grep: bool = False) -> tuple[int, str]:
        document = parse_workflow_yaml(self.build)
        steps = document["jobs"]["todo-count"]["steps"]
        matches = [step for step in steps if step.get("name") == "Count TODO/FIXME/HACK comments"]
        self.assertEqual(len(matches), 1)
        script = matches[0]["run"]
        with tempfile.TemporaryDirectory() as temp:
            workspace = Path(temp) / "workspace"
            for root in roots:
                (workspace / root).mkdir(parents=True)
            if roots:
                source = workspace / roots[0] / "Markers.cpp"
                source.write_text("".join(f"// TODO marker {n}\n" for n in range(markers)), encoding="utf-8")
            script_path = Path(temp) / "todo-count.sh"
            script_path.write_text(script, encoding="utf-8", newline="\n")
            output = Path(temp) / "github-output"
            output.write_text("", encoding="utf-8")
            env = dict(os.environ, GITHUB_OUTPUT=output.as_posix())
            # A shell function shadows grep on every host; a PATH shim does
            # not, because Git for Windows' bash launcher re-prepends usr/bin.
            prelude = (
                'grep() { echo "grep: simulated read error" >&2; return 2; }; '
                if failing_grep else ""
            )
            result = subprocess.run(
                [bash_executable(), "-c", prelude + '. "$0"', script_path.as_posix()],
                cwd=workspace,
                env=env,
                capture_output=True,
                text=True,
                timeout=60,
            )
            return result.returncode, output.read_text(encoding="utf-8") + result.stdout + result.stderr

    def test_todo_count_scan_failure_cannot_report_zero_markers(self) -> None:
        roots = ("SparkEngine/Source", "SparkEditor/Source", "GameModules")

        status, log = self._run_todo_count(roots=roots, markers=0)
        self.assertEqual(status, 0, log)
        self.assertIn("count=0", log)

        status, log = self._run_todo_count(roots=roots, markers=3)
        self.assertEqual(status, 0, log)
        self.assertIn("count=3", log)

        status, log = self._run_todo_count(roots=roots, markers=21)
        self.assertNotEqual(status, 0, log)

        # A missing source root once made grep exit 2, which `|| true`
        # converted into a clean zero count.
        status, log = self._run_todo_count(roots=roots[:2], markers=0)
        self.assertNotEqual(status, 0, log)
        self.assertNotIn("count=0", log)

        status, log = self._run_todo_count(roots=roots, markers=0, failing_grep=True)
        self.assertNotEqual(status, 0, log)
        self.assertNotIn("count=0", log)

    def test_required_jobs_have_no_step_bypass_or_unreviewed_suppression(self) -> None:
        self.assertEqual(required_job_bypass_errors(parse_workflow_yaml(self.build)), [])

    def test_required_job_bypass_detector_rejects_hostile_mutations(self) -> None:
        import copy

        baseline = parse_workflow_yaml(self.build)

        def run_tests_step(document: dict) -> dict:
            steps = document["jobs"]["build-linux-gcc"]["steps"]
            return next(step for step in steps if step.get("name") == "Run Tests")

        advisory = copy.deepcopy(baseline)
        run_tests_step(advisory)["continue-on-error"] = True
        self.assertIn(
            "build-linux-gcc step 'Run Tests' declares continue-on-error",
            required_job_bypass_errors(advisory),
        )

        # Even an explicit false is rejected: the key is a toggle away from a bypass.
        explicit_false = copy.deepcopy(baseline)
        run_tests_step(explicit_false)["continue-on-error"] = False
        self.assertTrue(required_job_bypass_errors(explicit_false))

        for suffix in (" || true", " || :", ' || echo "ignored"', " || exit 0"):
            with self.subTest(suffix=suffix):
                suppressed = copy.deepcopy(baseline)
                step = run_tests_step(suppressed)
                step["run"] = step["run"].replace(
                    "--output-junit ctest-junit.xml 2>&1 | tee test-results.log",
                    "--output-junit ctest-junit.xml 2>&1 | tee test-results.log" + suffix,
                )
                self.assertNotEqual(step["run"], run_tests_step(baseline)["run"])
                self.assertTrue(
                    any("suppresses a failure without review" in error for error in required_job_bypass_errors(suppressed))
                )

        # Reverting the todo-count scan to the old swallowed-grep form is rejected.
        legacy = copy.deepcopy(baseline)
        todo = next(step for step in legacy["jobs"]["todo-count"]["steps"] if step.get("name") == "Count TODO/FIXME/HACK comments")
        todo["run"] += "\ngrep -rn 'TODO' SparkEngine/Source > todo-list.log || true\n"
        self.assertTrue(
            any(error.startswith("todo-count step") for error in required_job_bypass_errors(legacy))
        )

        # A reviewed line cannot be silently moved into an evidence step.
        moved = copy.deepcopy(baseline)
        step = run_tests_step(moved)
        step["run"] += "\nfind build -name '*.pch' -delete 2>/dev/null || true\n"
        self.assertTrue(
            any("'Run Tests' suppresses a failure without review" in error for error in required_job_bypass_errors(moved))
        )

    def test_check_format_routes_every_tracked_cxx_suffix(self) -> None:
        script = CHECK_FORMAT_SCRIPT.read_text(encoding="utf-8")
        roots_match = re.search(r"(?m)^FORMAT_ROOTS=\((?P<roots>[^)]*)\)\s*$", script)
        self.assertIsNotNone(roots_match)
        assert roots_match is not None
        self.assertEqual(tuple(roots_match.group("roots").split()), FORMAT_ROOTS)

        routed = format_filter_suffixes(script)
        present: dict[str, str] = {}
        for root in FORMAT_ROOTS:
            for directory, _dirs, files in os.walk(REPO_ROOT / root):
                if "Metal" in Path(directory).relative_to(REPO_ROOT).parts:
                    continue
                for file_name in files:
                    suffix = Path(file_name).suffix.lower()
                    if suffix in CXX_SOURCE_SUFFIXES:
                        present.setdefault(suffix, str(Path(directory, file_name).relative_to(REPO_ROOT)))
        self.assertIn(".cpp", present)
        missing = {suffix: example for suffix, example in present.items() if suffix not in routed}
        self.assertEqual(missing, {}, "check-format silently skips tracked C/C++ sources")

    def test_check_format_runs_the_tested_script_fail_closed(self) -> None:
        script = CHECK_FORMAT_SCRIPT.read_text(encoding="utf-8")
        self.assertEqual(check_format_gate_errors(parse_workflow_yaml(self.build), script), [])

    def test_check_format_gate_contract_rejects_each_bypass(self) -> None:
        baseline = parse_workflow_yaml(self.build)
        script = CHECK_FORMAT_SCRIPT.read_text(encoding="utf-8")

        def step(jobs: dict, job_id: str, name: str) -> dict:
            return next(item for item in jobs[job_id]["steps"] if item.get("name") == name)

        def mutate(change, mutated_script: str = script) -> list[str]:
            document = copy.deepcopy(baseline)
            change(document["jobs"])
            return check_format_gate_errors(document, mutated_script)

        format_step = lambda jobs: step(jobs, "check-format", "Check formatting")  # noqa: E731
        test_step = lambda jobs: step(jobs, "validate-ci-tools", "Test check-format controlled failures")  # noqa: E731
        cases = (
            (lambda jobs: format_step(jobs).update({"continue-on-error": True}), "declares continue-on-error"),
            (lambda jobs: format_step(jobs).update({"if": "success()"}), "declares if"),
            (lambda jobs: format_step(jobs).update({"shell": "bash {0}"}), "without errexit"),
            (lambda jobs: format_step(jobs).update({"run": CHECK_FORMAT_COMMAND + " || true"}), "must run exactly"),
            (lambda jobs: format_step(jobs).update({"run": "echo skipped"}), "must run exactly"),
            (lambda jobs: format_step(jobs).pop("env"), "FORMAT_BASE_SHA"),
            (lambda jobs: jobs["check-format"].update({"continue-on-error": True}), "job-level continue-on-error"),
            (lambda jobs: test_step(jobs).update({"continue-on-error": True}), "declares continue-on-error"),
            (lambda jobs: jobs["validate-ci-tools"]["steps"].remove(test_step(jobs)), "has 0"),
        )
        for change, expected in cases:
            with self.subTest(expected=expected):
                errors = mutate(change)
                self.assertTrue(any(expected in error for error in errors), errors)

        no_errexit = script.replace("set -euo pipefail\n", "set -uo pipefail\n", 1)
        self.assertIn("must start with 'set -euo pipefail'", " ".join(mutate(lambda jobs: None, no_errexit)))
        swallowed = script.replace('exit "$FORMAT_STATUS"', 'exit "$FORMAT_STATUS" || :')
        self.assertIn("suppresses a failure", " ".join(mutate(lambda jobs: None, swallowed)))
        early_pass = script.replace("set -euo pipefail\n", "set -euo pipefail\nexit 0\n", 1)
        self.assertIn("exit 0 only", " ".join(mutate(lambda jobs: None, early_pass)))

    def test_docs_health_is_a_fail_closed_required_gate_dependency(self) -> None:
        site_data = parse_workflow_yaml(SITE_DATA_WORKFLOW.read_text(encoding="utf-8"))
        self.assertEqual(docs_health_gate_errors(parse_workflow_yaml(self.build), site_data), [])

    def test_docs_health_gate_contract_rejects_each_bypass(self) -> None:
        baseline = parse_workflow_yaml(self.build)
        site_data = parse_workflow_yaml(SITE_DATA_WORKFLOW.read_text(encoding="utf-8"))
        links_step = "Generate and validate exact-commit API documentation"
        check_step = "Prove isolated deterministic currentness and clean checkout"

        def step(jobs: dict, name: str) -> dict:
            return next(item for item in jobs[DOCS_HEALTH_JOB]["steps"] if item.get("name") == name)

        def gate_env(jobs: dict) -> dict:
            return next(item["env"] for item in jobs["required-ci-gate"]["steps"] if "env" in item)

        def drop_links(jobs: dict) -> None:
            target = step(jobs, links_step)
            target["run"] = "\n".join(line for line in target["run"].splitlines()
                                      if "validate_docs_links.py" not in line and "--generated-root" not in line)

        def replace_run(jobs: dict, name: str, old: str, new: str) -> None:
            target = step(jobs, name)
            self.assertIn(old, target["run"])
            target["run"] = target["run"].replace(old, new)

        def drop_from_inventory(jobs: dict) -> None:
            env = gate_env(jobs)
            env["EXPECTED_REQUIRED_JOBS_JSON"] = env["EXPECTED_REQUIRED_JOBS_JSON"].replace(',"docs-health"', "")

        check_command = "bash docs/update-all-docs.sh check"
        cases = (
            (lambda jobs: jobs["required-ci-gate"]["needs"].remove(DOCS_HEALTH_JOB), "does not need docs-health"),
            (drop_from_inventory, "not in EXPECTED_REQUIRED_JOBS_JSON"),
            (lambda jobs: jobs[DOCS_HEALTH_JOB].update({"continue-on-error": True}), "job-level continue-on-error"),
            (lambda jobs: step(jobs, check_step).update({"continue-on-error": True}), "declares continue-on-error"),
            (drop_links, "does not run python3 tools/site-data/validate_docs_links.py"),
            (lambda jobs: replace_run(jobs, check_step, check_command, check_command + " || true"),
             "suppresses a failure"),
            (lambda jobs: replace_run(jobs, links_step, "set -euo pipefail", "set -euo pipefail\nset +e"),
             "suppresses a failure"),
            (lambda jobs: jobs.pop(DOCS_HEALTH_JOB), "docs-health is missing from build.yml"),
        )
        for change, expected in cases:
            with self.subTest(expected=expected):
                document = copy.deepcopy(baseline)
                change(document["jobs"])
                errors = docs_health_gate_errors(document, site_data)
                self.assertTrue(any(expected in error for error in errors), errors)
        duplicated = copy.deepcopy(site_data)
        duplicated["jobs"][DOCS_HEALTH_JOB] = copy.deepcopy(baseline["jobs"][DOCS_HEALTH_JOB])
        self.assertIn("docs-health must not be duplicated in site-data.yml",
                      docs_health_gate_errors(baseline, duplicated))

    def test_clang_tidy_inventory_covers_all_shipped_source_roots(self) -> None:
        block = self.build[self.build.index("\n  clang-tidy:\n"):]
        block = block[:block.index("\n  # ===========================================================================", 1)]
        self.assertNotIn("head -z", block)
        self.assertIn("file_count=$(tr -cd '\\0' < clang-tidy-files.list | wc -c)", block)
        self.assertIn('if [ "$file_count" -eq 0 ]; then', block)
        self.assertIn('if [ ! -d "$root" ]; then', block)
        for root in CLANG_TIDY_SOURCE_ROOTS:
            self.assertIn(f"            {root}\n", block)

    def test_required_ci_verifier_covers_every_declared_job(self) -> None:
        document = parse_workflow_yaml(self.build)
        gate = document["jobs"]["required-ci-gate"]
        declared_jobs = gate["needs"]
        verifier = next(
            step
            for step in gate["steps"]
            if step.get("name") == "Verify every required job succeeded"
        )
        enforced_jobs = json.loads(verifier["env"]["EXPECTED_REQUIRED_JOBS_JSON"])
        self.assertEqual(enforced_jobs, declared_jobs)

    def test_ci100_controlled_failure_classes_map_to_gated_required_jobs(self) -> None:
        """The driver's actual class plan must target a required job and its real check."""

        patch_targets = {
            "test": "Tests/TestMathUtils.cpp",
            "sanitizer": "Tests/TestObjectPool.cpp",
            "format": "Tests/TestMathUtils.cpp",
            "threshold": "scripts/coverage-report.sh",
            "registration": "Tests/TestCI100RegistrationProbe.cpp",
            "validation": "docs/readiness/work-items/40-installer-governance-docs.json",
        }
        check_commands = {
            "test": "ctest",
            "sanitizer": "run-sanitizer-tests.sh",
            "format": "check-format-changed.sh",
            "threshold": "scripts/coverage-report.sh",
            "registration": "tools/check-test-registration.sh",
            "validation": "tools/site-data/validate.py --docs",
        }
        self.assertEqual(set(controlled_failure_driver.CLASS_PLAN), set(patch_targets))
        document = parse_workflow_yaml(self.build)
        gate = document["jobs"]["required-ci-gate"]
        needs = gate["needs"]
        verifier = next(
            step
            for step in gate["steps"]
            if step.get("name") == "Verify every required job succeeded"
        )
        inventory = json.loads(verifier["env"]["EXPECTED_REQUIRED_JOBS_JSON"])
        for failure_class, (patch_name, job, display_name, step_name) in controlled_failure_driver.CLASS_PLAN.items():
            with self.subTest(failure_class=failure_class):
                self.assertIn(job, REQUIRED_CI_JOBS, f"{failure_class}: {job} is not a required job")
                self.assertIn(job, needs, f"{failure_class}: {job} is not in required-ci-gate needs")
                self.assertIn(job, inventory, f"{failure_class}: {job} is not in EXPECTED_REQUIRED_JOBS_JSON")
                self.assertIsInstance(
                    document["jobs"].get(job), dict, f"{failure_class}: {job} is missing from build.yml"
                )
                job_spec = document["jobs"][job]
                self.assertEqual(job_spec.get("name", job), display_name)
                steps = [step for step in job_spec["steps"] if isinstance(step, dict)
                         and step.get("name") == step_name]
                self.assertEqual(len(steps), 1, f"{failure_class}: expected check step missing")
                self.assertIn(check_commands[failure_class], steps[0].get("run", ""))
                patch = controlled_failure_driver.PATCH_DIR / patch_name
                self.assertTrue(patch.is_file())
                targets = re.findall(r"^diff --git a/\S+ b/(\S+)$",
                                     patch.read_text(encoding="utf-8"), re.MULTILINE)
                self.assertEqual(targets, [patch_targets[failure_class]])

    def test_license_compliance_job_is_required_and_fail_closed(self) -> None:
        document = parse_workflow_yaml(self.build)
        job = document["jobs"].get("license-compliance")
        self.assertIsInstance(job, dict)
        assert isinstance(job, dict)
        report = document["jobs"]["report-ci-errors"]
        self.assertIn("license-compliance", report["needs"])
        self.assertEqual(job.get("runs-on"), "ubuntu-24.04")
        self.assertEqual(job.get("permissions"), {"contents": "read"})
        self.assertNotIn("if", job)
        self.assertNotIn("continue-on-error", job)

        steps = job.get("steps")
        self.assertIsInstance(steps, list)
        assert isinstance(steps, list)
        legal_steps = [
            step
            for step in steps
            if isinstance(step, dict) and step.get("name") == "Run legal contract validator"
        ]
        self.assertEqual(len(legal_steps), 1)
        legal_step = legal_steps[0]
        self.assertNotIn("if", legal_step)
        self.assertNotIn("continue-on-error", legal_step)
        self.assertEqual(
            str(legal_step.get("run", "")).strip(),
            "set -euo pipefail\ntimeout 3m python3 tools/site-data/validate.py --legal",
        )
        self.assertNotIn("|| true", str(legal_step.get("run", "")))

    def test_release_workflow_is_yaml_parseable(self) -> None:
        document = yaml.safe_load(self.release)
        self.assertIsInstance(document, dict)
        self.assertIn("jobs", document)

    def test_git_bash_is_available_to_release_workflow_fixtures(self) -> None:
        self.assertTrue(Path(bash_executable()).is_file())

    @unittest.skipUnless(os.name == "nt", "Windows release fixture shell selection")
    def test_windows_release_fixtures_prefer_git_bash_over_wsl_launcher(self) -> None:
        """Fixture cwd/env semantics must match the Windows release workflow shell."""
        expected = Path(os.environ.get("ProgramFiles", r"C:\Program Files")) / "Git" / "bin" / "bash.exe"
        self.assertTrue(expected.is_file(), f"Git Bash is unavailable at {expected}")
        self.assertEqual(Path(bash_executable()).resolve(), expected.resolve())

    @unittest.skipUnless(os.name == "nt", "Windows release fixture shell selection")
    def test_windows_release_fixtures_reject_wsl_launcher_when_git_bash_is_absent(self) -> None:
        """WSL's launcher cannot silently replace the workflow's Git Bash semantics."""
        wsl_launcher = Path(os.environ["LOCALAPPDATA"]) / "Microsoft" / "WindowsApps" / "bash.exe"
        self.assertTrue(wsl_launcher.is_file(), f"WSL launcher fixture is unavailable at {wsl_launcher}")
        with mock.patch.object(Path, "is_file", return_value=False), \
                mock.patch.object(shutil, "which", return_value=str(wsl_launcher)):
            with self.assertRaisesRegex(FileNotFoundError, "Git Bash"):
                bash_executable()

    def test_ci_runs_release_acceptance_gate_regressions(self) -> None:
        validation = yaml_section(self.build, "validate-ci-tools", indent=2)
        acceptance_tests = named_step(validation, "Test release acceptance publication gate")
        self.assertTrue(
            exact_field(
                acceptance_tests,
                "run",
                "python3 .github/scripts/test-release-acceptance-gate.py",
                indent=6,
            )
        )

    def test_static_build_matrix_baseline_does_not_duplicate_producer_enforcement(self) -> None:
        static_validation = yaml_section(self.build, "validate-ci-tools", indent=2)
        structural_producer = yaml_section(self.build, "build-windows-shipping", indent=2)
        enforcement_name = "- name: Record build-matrix evidence"

        self.assertNotIn(enforcement_name, static_validation)
        self.assertEqual(structural_producer.count(enforcement_name), 1)
        self.assertIn("Compare reviewed build-matrix findings", static_validation)
        self.assertIn("Upload deterministic build-matrix evidence", static_validation)

    def test_release_artifact_builders_use_explicit_runner_images(self) -> None:
        for workflow in (self.build, self.release):
            self.assertNotIn("windows-latest", workflow)
            self.assertNotIn("macos-latest", workflow)
        self.assertIn("runs-on: windows-2025-vs2026", self.build)
        self.assertIn("- os: windows-2022", self.build)
        self.assertIn("- os: macos-15", self.build)
        self.assertIn("- os: windows-2022", self.release)
        self.assertIn("- os: macos-15", self.release)

    def test_macos_install_rpath_is_initialized_before_engine_targets(self) -> None:
        """Installed macOS binaries must inherit the staged shared-library RPATH."""
        rpath = 'set(CMAKE_INSTALL_RPATH "@executable_path;@executable_path/../lib")'
        self.assertEqual(self.cmake.count(rpath), 1)
        rpath_position = self.cmake.index(rpath)
        first_engine_library = self.cmake.index("add_library(SparkEngineLib STATIC")
        first_engine_executable = self.cmake.index("add_executable(SparkEngine")
        self.assertLess(rpath_position, first_engine_library)
        self.assertLess(rpath_position, first_engine_executable)
        self.assertIn("set(CMAKE_MACOSX_RPATH ON)", self.cmake)
        self.assertIn("set(CMAKE_BUILD_WITH_INSTALL_RPATH ON)", self.cmake)

    def test_linux_install_rpath_is_initialized_before_engine_targets(self) -> None:
        """Installed Linux binaries must resolve shared libraries from package lib/."""
        rpath = 'set(CMAKE_INSTALL_RPATH "$ORIGIN/../lib")'
        self.assertEqual(self.cmake.count(rpath), 1)
        rpath_position = self.cmake.index(rpath)
        first_engine_library = self.cmake.index("add_library(SparkEngineLib STATIC")
        first_engine_executable = self.cmake.index("add_executable(SparkEngine")
        self.assertLess(rpath_position, first_engine_library)
        self.assertLess(rpath_position, first_engine_executable)

    def test_installed_template_smoke_captures_sandboxed_engine_log(self) -> None:
        """GUI-subsystem Windows hosts must expose FileSink evidence to the verifier."""
        verifier = self.template_verifier
        self.assertIn('COMMAND "${CMAKE_COMMAND}" -E env', verifier)
        self.assertIn('"LOCALAPPDATA=${live_smoke_user_data}"', verifier)
        self.assertIn('"XDG_DATA_HOME=${live_smoke_user_data}"', verifier)
        self.assertIn('file(GLOB live_smoke_logs "${live_smoke_user_data}/SparkEngine/Logs/', verifier)
        self.assertIn('file(READ "${live_smoke_log}" live_smoke_log_text)', verifier)
        self.assertIn('string(APPEND live_smoke_log_output', verifier)
        self.assertIn(
            'set(live_smoke_output "${live_smoke_stdout}${live_smoke_stderr}${live_smoke_log_output}")',
            verifier,
        )

    def test_template_bridge_emits_opt_in_smoke_evidence_marker(self) -> None:
        """Module-local logging must not be the only scene-ownership evidence."""
        self.assertIn("SPARK_TEMPLATE_LIVE_SMOKE_EVIDENCE", self.template_runtime)
        self.assertIn('".spark-template-live-smoke.log"', self.template_runtime)
        self.assertIn('"SPARK_TEMPLATE_LIVE_SMOKE_EVIDENCE=1"', self.template_verifier)
        self.assertIn('file(READ "${live_smoke_evidence}" live_smoke_evidence_output)', self.template_verifier)
        self.assertIn('string(APPEND live_smoke_output "${live_smoke_evidence_output}")', self.template_verifier)
        # The public starter opens the session. The host owns the scene and
        # writes the marker only after it has accepted the candidate.
        self.assertIn("m_scene = context->GetTemplateSceneService()", self.fps_template)
        self.assertIn('m_session = m_scene->OpenSession("FPSStarter")', self.fps_template)
        self.assertIn("m_scene->LoadSceneFromCandidates(m_session, &candidate, 1)", self.fps_template)
        services = (REPO_ROOT / "SparkEngine/Source/Core/EngineSdkServices.cpp").read_text(encoding="utf-8")
        self.assertIn("return active.Load(m_context, paths, count)", services)
        self.assertIn("scene.Load(&context, name, {relative}, accept)", services)
        self.assertIn(
            "Spark::Templates::EmitLiveSmokeEvidence(m_moduleName, m_projectRoot, candidate, m_ownedEntities.size())",
            self.template_runtime,
        )

    def test_posix_sdl_install_uses_regular_files_for_portable_archives(self) -> None:
        """Portable POSIX packages must dereference SDL2 links without renaming its ABI."""
        start = self.cmake.index("if(TARGET SDL2 AND EXISTS")
        end = self.cmake.index("set(SPARK_PACKAGE_HAS_CURL", start)
        sdl_install = self.cmake[start:end]
        self.assertIn("install(CODE", sdl_install)
        self.assertIn('file(GLOB _spark_sdl2_entries "${_spark_sdl2_libdir}/libSDL2*")', sdl_install)
        self.assertIn('if(IS_SYMLINK "${_spark_sdl2_entry}")', sdl_install)
        self.assertIn('file(REAL_PATH "${_spark_sdl2_entry}" _spark_sdl2_resolved)', sdl_install)
        self.assertIn('file(REMOVE "${_spark_sdl2_entry}")', sdl_install)
        self.assertIn('file(COPY_FILE "${_spark_sdl2_resolved}" "${_spark_sdl2_entry}")', sdl_install)

    def test_standard_test_evidence_rejects_scrub_removal_or_reordering(self) -> None:
        vs2022 = yaml_section(self.build, "build-windows-vs2022", indent=2)
        scrub = named_step(vs2022, "Scrub restored test evidence")
        configure = named_step(vs2022, "Configure CMake (VS 2022 / v143)")
        removed = self.build.replace(scrub, "", 1)
        moved = self.build.replace(scrub, "", 1).replace(
            configure,
            f"{configure}\n{scrub}",
            1,
        )
        for label, mutated in (("removed", removed), ("moved", moved)):
            with self.subTest(mutation=label):
                self.assertNotEqual(mutated, self.build, "mutation fixture did not alter YAML")
                self.assertTrue(standard_test_evidence_errors(mutated), label)

    def test_standard_test_evidence_rejects_missing_per_file_postcondition(self) -> None:
        mutated = self.build.replace("        test -s build/SparkTests.log\n", "", 1)
        self.assertNotEqual(mutated, self.build, "mutation fixture did not alter YAML")
        self.assertTrue(standard_test_evidence_errors(mutated))

    def test_standard_test_evidence_scrub_must_run_after_failed_restore(self) -> None:
        mutated = self.build.replace(
            "    - name: Scrub restored test evidence\n      if: always()\n",
            "    - name: Scrub restored test evidence\n",
            1,
        )
        self.assertNotEqual(mutated, self.build, "mutation fixture did not alter YAML")
        self.assertTrue(standard_test_evidence_errors(mutated))

    def test_standard_test_evidence_summary_and_upload_must_run_after_failure(self) -> None:
        vs2022 = yaml_section(self.build, "build-windows-vs2022", indent=2)
        summary = named_step(vs2022, "Validate and summarize test statistics")
        upload = named_step(vs2022, "Upload machine-readable test results")
        mutations = {
            "summary": self.build.replace(
                summary,
                summary.replace("if: always()", "if: success()", 1),
                1,
            ),
            "upload": self.build.replace(
                upload,
                upload.replace("if: always()", "if: success()", 1),
                1,
            ),
        }
        for label, mutated in mutations.items():
            with self.subTest(mutation=label):
                self.assertNotEqual(mutated, self.build, "mutation fixture did not alter YAML")
                self.assertTrue(standard_test_evidence_errors(mutated), label)

    def test_required_workflow_rejects_removed_wrapper_recovery_harness(self) -> None:
        validation = yaml_section(self.build, "validate-ci-tools", indent=2)
        harness = named_step(validation, "Test granular SparkTests wrapper failure recovery")
        mutated = self.build.replace(harness, "", 1)
        self.assertNotEqual(mutated, self.build, "mutation fixture did not alter YAML")
        self.assertTrue(required_workflow_errors(mutated))

    def test_telemetry_fold_preserves_build_budget_and_diagnostics(self) -> None:
        security = yaml_section(self.build, "security-runtime", indent=2)
        configure = named_step(security, "Configure Linux Shipping security tests")
        build = named_step(security, "Build security runtime targets")
        telemetry = named_step(security, "Run telemetry spool integration test")
        extract = named_step(security, "Extract security runtime error summary")
        mutations = {
            "budget raised": security.replace("timeout-minutes: 60", "timeout-minutes: 61", 1),
            "budget removed": security.replace("    timeout-minutes: 60\n", "", 1),
            "duplicate configure": security.replace(
                configure, configure + configure.replace("name: Configure", "name: Reconfigure", 1), 1
            ),
            "duplicate build": security.replace(
                build, build + build.replace("name: Build", "name: Rebuild", 1), 1
            ),
            "telemetry log lost": security.replace(
                telemetry, telemetry.replace("tee telemetry-tests.log", "tee discarded.log", 1), 1
            ),
            "telemetry diagnostic input lost": security.replace(
                extract, extract.replace("telemetry-tests.log", "unrelated-tests.log", 1), 1
            ),
            "telemetry diagnostic extraction lost": security.replace(extract, "", 1),
            "telemetry diagnostic extraction only on success": security.replace(
                extract, extract.replace("if: failure()", "if: success()", 1), 1
            ),
        }
        self.assertEqual(required_workflow_errors(self.build), [])
        for label, mutated in mutations.items():
            with self.subTest(mutation=label):
                self.assertNotEqual(mutated, security, "mutation fixture did not alter YAML")
                self.assertTrue(required_workflow_errors(self.build.replace(security, mutated, 1)), label)

    def test_telemetry_ctest_selector_is_fail_closed(self) -> None:
        self.assertEqual(telemetry_ctest_contract_errors(self.tests_cmake), [])
        selected_tests = re.findall(
            r"^TEST\(Telemetry_SpoolRecovery(?:_[A-Za-z0-9_]+)?\)\s*$",
            self.test_telemetry_spool,
            flags=re.MULTILINE,
        )
        self.assertEqual(len(selected_tests), TELEMETRY_EXPECTED_COUNT)

    def test_telemetry_ctest_selector_rejects_hostile_mutations(self) -> None:
        mutations = {
            "missing source": self.tests_cmake.replace("    TestTelemetrySpool.cpp\n", "", 1),
            # Anchored on TelemetrySpool: other tests precede it with the same
            # flag and count, and mutating one of those leaves this contract
            # untouched.
            "warning downgrade": self.tests_cmake.replace(
                "add_test(NAME TelemetrySpool COMMAND $<TARGET_FILE:SparkTests> --warn-is-error)",
                "add_test(NAME TelemetrySpool COMMAND $<TARGET_FILE:SparkTests>)",
                1,
            ),
            "selector widened": self.tests_cmake.replace(
                "SPARK_TEST_NAME=Telemetry_SpoolRecovery",
                "SPARK_TEST_NAME=Telemetry_",
                1,
            ),
            "selected count reduced": self.tests_cmake.replace(
                f"SPARK_TEST_NAME=Telemetry_SpoolRecovery;SPARK_TEST_EXPECT_COUNT={TELEMETRY_EXPECTED_COUNT}",
                f"SPARK_TEST_NAME=Telemetry_SpoolRecovery;SPARK_TEST_EXPECT_COUNT={TELEMETRY_EXPECTED_COUNT - 1}",
                1,
            ),
        }
        for label, mutated in mutations.items():
            with self.subTest(mutation=label):
                self.assertNotEqual(mutated, self.tests_cmake, "mutation fixture did not alter CMake")
                self.assertTrue(telemetry_ctest_contract_errors(mutated), label)

    def test_required_workflow_semantics_reject_hostile_mutations(self) -> None:
        mutations: dict[str, str] = {}
        mutations["suppressed runner"] = self.build.replace(
            "          -- build/bin/SparkTests --warn-is-error --shuffle 123",
            "          -- build/bin/SparkTests --warn-is-error --shuffle 123 || true",
            1,
        )
        mutations["continue on error"] = self.build.replace(
            "    - name: Run Tests under ASan + UBSan + LSan",
            "    - name: Run Tests under ASan + UBSan + LSan\n      continue-on-error: true",
            1,
        )
        mutations["duplicate seed"] = self.build.replace(
            "-- build/bin/SparkTests --warn-is-error --shuffle 123",
            "-- build/bin/SparkTests --warn-is-error --shuffle 123 --shuffle 999",
            1,
        )
        mutations["weakened timeout"] = self.build.replace(
            "build-linux-asan:\n    runs-on: ubuntu-24.04\n    timeout-minutes: 90",
            "build-linux-asan:\n    runs-on: ubuntu-24.04\n    timeout-minutes: 91",
            1,
        )
        mutations["conditional runner"] = self.build.replace(
            "    - name: Run Tests under ASan + UBSan + LSan",
            "    - name: Run Tests under ASan + UBSan + LSan\n      if: false",
            1,
        )
        mutations["matrix bypass"] = self.build.replace(
            "build-linux-asan:\n    runs-on: ubuntu-24.04",
            "build-linux-asan:\n    strategy:\n      matrix:\n        enabled: [false]\n    runs-on: ubuntu-24.04",
            1,
        )
        mutations["missing telemetry step"] = self.build.replace(
            "    - name: Run telemetry spool integration test",
            "    - name: Run telemetry spool smoke",
            1,
        )
        mutations["optional telemetry step"] = self.build.replace(
            "    - name: Run telemetry spool integration test",
            "    - name: Run telemetry spool integration test\n      continue-on-error: true",
            1,
        )
        mutations["telemetry rebuilt in a separate job"] = self.build.replace(
            "  security-runtime:\n    name: \"Security Runtime\"",
            "  telemetry-integration:\n    name: \"Telemetry Integration\"\n    runs-on: ubuntu-24.04\n"
            "    steps:\n    - name: Build\n      run: cmake --build --preset linux-shipping --target SparkTests\n\n"
            "  security-runtime:\n    name: \"Security Runtime\"",
            1,
        )
        mutations["optional security runtime job"] = self.build.replace(
            "  security-runtime:\n    name: \"Security Runtime\"",
            "  security-runtime:\n    name: \"Security Runtime\"\n    continue-on-error: true",
            1,
        )
        mutations["telemetry zero-test bypass"] = self.build.replace(
            "ctest --test-dir build/linux-shipping --output-on-failure --no-tests=error \\\n"
            "          -R '^TelemetrySpool$'",
            "ctest --test-dir build/linux-shipping --output-on-failure \\\n"
            "          -R '^TelemetrySpool$'",
            1,
        )
        mutations["telemetry selector drift"] = self.build.replace(
            "-R '^TelemetrySpool$'",
            "-R 'Telemetry'",
            1,
        )
        mutations["security runtime report dependency removed"] = self.build.replace(
            "      - network-security\n      - security-runtime\n      - network-integration",
            "      - network-security\n      - network-integration",
            1,
        )
        mutations["security runtime gate dependency removed"] = self.build.replace(
            "      - build-linux-tsan\n      - security-runtime\n      - build-windows-vs2022",
            "      - build-linux-tsan\n      - build-windows-vs2022",
            1,
        )
        mutations["network security empty label allowed"] = self.build.replace(
            "ctest --test-dir build/linux-shipping --output-on-failure --no-tests=error \\\n"
            "          -L '^network-security$'",
            "ctest --test-dir build/linux-shipping --output-on-failure \\\n"
            "          -L '^network-security$'",
            1,
        )
        mutations["network security label drift"] = self.build.replace(
            "-L '^network-security$'",
            "-L 'network'",
            1,
        )
        mutations["network security gate dependency removed"] = self.build.replace(
            "      - module-evidence\n      - network-security\n",
            "      - module-evidence\n",
            1,
        )
        mutations["optional network security job"] = self.build.replace(
            "  network-security:\n    name: \"Network Security\"",
            "  network-security:\n    name: \"Network Security\"\n    continue-on-error: true",
            1,
        )
        mutations["security runtime empty selection allowed"] = self.build.replace(
            "ctest --test-dir build/linux-shipping --output-on-failure --no-tests=error \\\n          -R RemoteAdmin",
            "ctest --test-dir build/linux-shipping --output-on-failure \\\n          -R RemoteAdmin",
            1,
        )
        mutations["security runtime label dropped"] = self.build.replace(
            "for label in remote-admin gateway crash-security; do",
            "for label in remote-admin gateway; do",
            1,
        )
        mutations["security runtime crash-security executables unbuilt"] = self.build.replace(
            "SparkTests SparkCrashReporterManifestTests SparkCrashReporterConsentTests \\\n"
            "          SparkCrashReporterFakeGh 2>&1 | tee security-build.log",
            "SparkTests 2>&1 | tee security-build.log",
            1,
        )
        mutations["security runtime off shipping"] = self.build.replace(
            "cmake --preset linux-shipping -DBUILD_TESTS=ON 2>&1 | tee security-configure.log",
            "cmake --preset linux-gcc-release -DBUILD_TESTS=ON 2>&1 | tee security-configure.log",
            1,
        )
        mutations["network integration smoke selector drift"] = self.build.replace(
            "-R '^SparkServerGatewayProcessSmoke$'",
            "-R 'ProcessSmoke'",
            1,
        )
        mutations["network integration made advisory"] = self.build.replace(
            "  network-integration:\n    name: \"Network Integration\"\n",
            "  network-integration:\n    name: \"Network Integration\"\n    continue-on-error: true\n",
            1,
        )
        mutations["network integration report dependency removed"] = self.build.replace(
            "      - security-runtime\n      - network-integration\n    runs-on:",
            "      - security-runtime\n    runs-on:",
            1,
        )
        mutations["required gate verifier removed"] = self.build.replace(
            "      - name: Verify every required job succeeded",
            "      - name: Required job summary only",
            1,
        )
        mutations["required gate verifier bypassed"] = self.build.replace(
            "        run: python3 .github/scripts/verify-required-jobs.py --json-out required-ci-gate.json",
            "        run: 'true'",
            1,
        )
        mutations["required gate needs evidence removed"] = self.build.replace(
            "          NEEDS_JSON: ${{ toJSON(needs) }}\n"
            "          EXPECTED_REQUIRED_JOBS_JSON:",
            "          NEEDS_JSON: '{}'\n"
            "          EXPECTED_REQUIRED_JOBS_JSON:",
            1,
        )
        mutations["path filter"] = self.build.replace(
            "  push:\n    branches: [ main, develop, Working, 'release/**' ]",
            "  push:\n    branches: [ main, develop, Working, 'release/**' ]\n    paths-ignore: ['**']",
            1,
        )
        mutations["conditional aggregate"] = self.build.replace(
            "  aggregate-test-stats:\n    name: \"Aggregate test and source statistics\"\n    if: always()",
            "  aggregate-test-stats:\n    name: \"Aggregate test and source statistics\"\n    if: false",
            1,
        )
        mutations["cancel pushed SHA"] = self.build.replace(
            "  cancel-in-progress: ${{ github.event_name == 'pull_request' }}",
            "  cancel-in-progress: true",
            1,
        )
        mutations["suppressed published verifier"] = self.build.replace(
            "          --timeout-seconds 1800\n\n    - name: Extract error summary",
            "          --timeout-seconds 1800 || true\n\n    - name: Extract error summary",
            1,
        )
        mutations["security runtime crash-canary selector dropped"] = self.build.replace(
            "-L '^crash-canary$'", "-L '^crash-security$'", 1
        )
        for label, mutated in mutations.items():
            with self.subTest(mutation=label):
                self.assertNotEqual(mutated, self.build, "mutation fixture did not alter YAML")
                self.assertTrue(required_workflow_errors(mutated), label)

    def test_required_gate_record_upload_survives_gate_failure(self) -> None:
        self.assertEqual(required_workflow_errors(self.build), [])
        gate = yaml_section(self.build, "required-ci-gate", indent=2)
        upload = named_step(gate, "Upload Required CI Gate record")
        self.assertIn("actions/upload-artifact@", upload)
        record_marker = "\n      - name: Upload Required CI Gate record\n        if: always()\n"
        name_marker = "name: required-ci-gate-${{ github.sha }}-${{ github.run_attempt }}"
        cases = {
            "upload skipped on red gate": (
                record_marker,
                record_marker.replace("if: always()", "if: success()"),
                "exact if: always()",
            ),
            "upload silently optional": (
                "          path: required-ci-gate.json\n"
                "          retention-days: ${{ env.ARTIFACT_RETENTION_DAYS }}\n"
                "          if-no-files-found: error\n",
                "          path: required-ci-gate.json\n"
                "          retention-days: ${{ env.ARTIFACT_RETENTION_DAYS }}\n"
                "          if-no-files-found: warn\n",
                "exact if-no-files-found: error",
            ),
            "upload not bound to exact sha": (
                name_marker,
                "name: required-ci-gate-latest",
                "exact name:",
            ),
            "upload suppresses failure": (
                record_marker,
                record_marker + "        continue-on-error: true\n",
                "must not suppress its own failure",
            ),
            "verifier writes no record": (
                "        run: python3 .github/scripts/verify-required-jobs.py --json-out required-ci-gate.json\n",
                "        run: python3 .github/scripts/verify-required-jobs.py\n",
                "must run the exact required-job script",
            ),
            "upload removed": (
                "      - name: Upload Required CI Gate record\n",
                "      - name: Upload gate notes\n",
                "Upload Required CI Gate record",
            ),
        }
        for label, (old, new, message) in cases.items():
            with self.subTest(mutation=label):
                self.assertEqual(self.build.count(old), 1, label)
                mutated = self.build.replace(old, new, 1)
                errors = required_workflow_errors(mutated)
                self.assertTrue(any(message in error for error in errors), errors)

    def test_detector_rejects_failed_producer_hidden_by_tee(self) -> None:
        fixture = """jobs:
  test:
    steps:
    - name: Unsafe pipeline
      shell: bash
      run: |
        false | tee result.log
"""
        self.assertEqual(unprotected_tee_steps(fixture), ["Unsafe pipeline"])

    def test_detector_accepts_pipefail_or_explicit_pipeline_status(self) -> None:
        pipefail_fixture = """jobs:
  test:
    steps:
    - name: Pipefail pipeline
      run: |
        set -o pipefail
        false | tee result.log
"""
        status_fixture = """jobs:
  test:
    steps:
    - name: Explicit status pipeline
      run: |
        set +e
        false | tee result.log
        command_status=${PIPESTATUS[0]}
        exit "$command_status"
"""
        self.assertEqual(unprotected_tee_steps(pipefail_fixture), [])
        self.assertEqual(unprotected_tee_steps(status_fixture), [])

    def test_detector_rejects_captured_status_that_never_controls_exit(self) -> None:
        fixture = """jobs:
  test:
    steps:
      - name: Captured but ignored
        run: |
          set +e
          false | tee result.log
          command_status=${PIPESTATUS[0]}
          echo "$command_status"
"""
        self.assertEqual(unprotected_tee_steps(fixture), ["Captured but ignored"])

    def test_detector_rejects_commented_or_late_pipefail(self) -> None:
        commented_fixture = """jobs:
  test:
    steps:
    - name: Comment is not protection
      run: |
        # set -o pipefail
        false | tee result.log
"""
        late_fixture = """jobs:
  test:
    steps:
    - name: Late protection
      run: |
        false | tee result.log
        set -o pipefail
"""
        self.assertEqual(
            unprotected_tee_steps(commented_fixture),
            ["Comment is not protection"],
        )
        self.assertEqual(unprotected_tee_steps(late_fixture), ["Late protection"])

    def test_repository_tee_pipelines_preserve_producer_failure(self) -> None:
        for path, workflow in ((BUILD_WORKFLOW, self.build), (RELEASE_WORKFLOW, self.release)):
            with self.subTest(workflow=path.name):
                self.assertEqual(unprotected_tee_steps(workflow), [])

    def test_release_and_publish_run_bodies_do_not_expand_untrusted_contexts(self) -> None:
        # zizmor template-injection: a job output, step output, input or variable
        # expanded inside a run script is spliced into the shell source. Each value
        # must reach the script through a step-level env: mapping instead. Step
        # outcome/conclusion and job result are fixed status enums, so they are exempt.
        forbidden = re.compile(
            r"\$\{\{\s*(?:needs|steps|inputs|vars)\.(?![\w-]+\.(?:outcome|conclusion|result)\s*\}\})"
        )
        for path in (RELEASE_WORKFLOW, BUILD_WORKFLOW, WORKFLOWS_DIR / "msvc.yml", WORKFLOWS_DIR / "site-data-publish.yml"):
            document = yaml.load(path.read_text(encoding="utf-8"), Loader=UniqueKeyLoader)
            for job_name, job in document["jobs"].items():
                for step in job.get("steps") or []:
                    run = step.get("run")
                    if isinstance(run, str):
                        with self.subTest(workflow=path.name, job=job_name, step=step.get("name")):
                            self.assertIsNone(forbidden.search(run))

    def test_versioned_publication_requires_ready_release_profile(self) -> None:
        self.assertEqual(versioned_publication_gate_errors(self.release), [])

    def test_final_publication_paths_use_acceptance_gate(self) -> None:
        self.assertEqual(release_acceptance_gate_errors(self.release), [])

    def test_release_acceptance_recovery_waits_for_patch_marker(self) -> None:
        self.assertEqual(release_acceptance_recovery_errors(self.release), [])

    def test_release_acceptance_gate_rejects_bare_patch_mutation(self) -> None:
        acceptance_command = 'python3 -I "$GITHUB_WORKSPACE/.github/scripts/release-acceptance-gate.py"'
        for step_name in (
            "Publish complete stable versioned release",
            "Publish complete nightly rolling release",
        ):
            step = named_step(self.release, step_name)
            mutated = self.release.replace(
                step,
                step.replace(acceptance_command, "gh api --method PATCH"),
                1,
            )
            with self.subTest(step_name=step_name):
                errors = release_acceptance_gate_errors(mutated)
                self.assertIn(
                    f"{step_name} must not publish through a bare gh API PATCH",
                    errors,
                )

    def test_release_timestamp_uses_authenticated_workflow_run_record(self) -> None:
        self.assertEqual(release_run_timestamp_errors(self.release), [])

    def test_release_timestamp_contract_rejects_hostile_mutations(self) -> None:
        timestamp = named_step(self.release, "Resolve workflow run start time")
        mutations = {
            "undefined context": self.release.replace(
                "${{ steps.run-start.outputs.started_at }}",
                "${{ github.run_started_at }}",
                1,
            ),
            "missing token": self.release.replace(
                timestamp,
                timestamp.replace(
                    "        GH_TOKEN: ${{ github.token }}",
                    "        GH_TOKEN:",
                    1,
                ),
                1,
            ),
            "wrong endpoint": self.release.replace(
                'repos/${GITHUB_REPOSITORY}/actions/runs/${GITHUB_RUN_ID}',
                'repos/${GITHUB_REPOSITORY}/commits/${GITHUB_RUN_ID}',
                1,
            ),
            "suppressed failure": self.release.replace(
                timestamp,
                timestamp.replace("          exit 1\n", "", 1),
                1,
            ),
            "continue on error": self.release.replace(
                "      id: run-start\n",
                "      id: run-start\n      continue-on-error: true\n",
                1,
            ),
        }
        for label, mutated in mutations.items():
            with self.subTest(mutation=label):
                self.assertNotEqual(mutated, self.release, "mutation fixture did not alter YAML")
                self.assertTrue(release_run_timestamp_errors(mutated), label)

    def test_versioned_publication_gate_rejects_hostile_mutations(self) -> None:
        readiness = named_step(
            self.release,
            "Verify stable-v1 candidate is qualified for versioned publication",
        )
        tag_binding = named_step(
            self.release, "Bind stable release tag to workflow commit"
        )
        gate_after_tag_binding = self.release.replace(readiness, "", 1).replace(
            tag_binding,
            f"{tag_binding}\n{readiness}",
            1,
        )
        mutations = {
            "condition bypass": self.release.replace(
                readiness,
                readiness.replace(
                    "      if: needs.prepare.outputs.is_versioned == 'true'",
                    "      if: needs.prepare.outputs.is_versioned == 'true' || github.event_name == 'workflow_dispatch'",
                    1,
                ),
                1,
            ),
            # The mutants are derived from the step itself rather than from a
            # copy of its command text: a hard-coded copy stops matching the
            # moment the command changes, and then "mutation not detected"
            # becomes "mutation never applied" -- a fixture that cannot fail.
            "suppressed validator": self.release.replace(
                readiness,
                suppress_run_command(readiness),
                1,
            ),
            "predecessor validator bypass": self.release.replace(
                readiness,
                readiness.replace(
                    "--require-predecessor-candidate",
                    "--require-candidate-ready",
                    1,
                ),
                1,
            ),
            "stable-v1 validator bypass": self.release.replace(
                readiness,
                readiness.replace(
                    "--require-candidate-ready",
                    "--require-predecessor-candidate",
                    1,
                ),
                1,
            ),
            "shell suppresses validator": self.release.replace(
                readiness,
                readiness.replace(
                    "      shell: bash",
                    "      shell: bash {0} || true",
                    1,
                ),
                1,
            ),
            "continue on error": self.release.replace(
                readiness,
                inject_before_run(readiness, "      continue-on-error: true"),
                1,
            ),
            "quoted continue on error": self.release.replace(
                readiness,
                inject_before_run(readiness, "      'continue-on-error': true"),
                1,
            ),
            "gate after tag mutation": gate_after_tag_binding,
        }
        for label, mutated in mutations.items():
            with self.subTest(mutation=label):
                self.assertNotEqual(mutated, self.release, "mutation fixture did not alter YAML")
                self.assertTrue(versioned_publication_gate_errors(mutated), label)

    def test_profile_required_gates_rejects_each_bypass_shape(self) -> None:
        # REL-190: the gates job must stay a named, unskippable, read-only,
        # fail-closed prerequisite of the environment-protected release job.
        # Each mutant names the error it must raise, so a mutant that merely
        # breaks parsing or trips an unrelated check cannot pass for detection.
        release_header = "  release:\n    needs: [prepare, profile-required-gates, build-windows,"
        gates_header = "  profile-required-gates:\n    needs: [prepare]\n"
        gates_permissions = "    permissions:\n      actions: read\n      contents: read\n      statuses: read\n"
        readiness = named_step(self.release, PROFILE_GATES_READINESS_STEP)
        checkout = named_step(self.release, PROFILE_GATES_CHECKOUT_STEP)
        required_ci = named_step(self.release, PROFILE_GATES_REQUIRED_CI_STEP)
        fuzz = named_step(self.release, PROFILE_GATES_FUZZ_STEP)
        qualify = named_step(self.release, PROFILE_GATES_QUALIFY_STEP)
        report = named_step(self.release, PROFILE_GATES_REPORT_STEP)
        tag_binding = named_step(self.release, "Bind stable release tag to workflow commit")
        for fixture in (release_header, gates_header, gates_permissions):
            self.assertEqual(self.release.count(fixture), 1, fixture)

        def release_if(condition: str) -> str:
            return self.release.replace(release_header, release_header.replace(
                "  release:\n", f"  release:\n    {condition}\n", 1
            ), 1)

        def gates_key(line: str) -> str:
            return self.release.replace(gates_header, f"{gates_header}    {line}\n", 1)

        def gates_permissions_as(line: str) -> str:
            return self.release.replace(gates_permissions, f"    {line}\n", 1)

        def replace_in(step: str, old: str, new: str) -> str:
            self.assertEqual(step.count(old), 1, old)
            return self.release.replace(step, step.replace(old, new, 1), 1)

        def move_into_release(step: str) -> str:
            return self.release.replace(step, "", 1).replace(tag_binding, f"{tag_binding}\n{step}", 1)

        def workflow_key(block: str) -> str:
            self.assertEqual(self.release.count("\njobs:\n"), 1)
            return self.release.replace("\njobs:\n", f"\n{block}\njobs:\n", 1)

        # A flow-mapping step is invisible to the line-oriented step matcher, and
        # a decoy copy of the real step inside a block scalar satisfies it, so
        # only the parsed-YAML contract can see that the readiness run is a no-op.
        readiness_no_op = self.release.replace(
            readiness,
            f'    - {{name: "{PROFILE_GATES_READINESS_STEP}", '
            "if: \"needs.prepare.outputs.is_versioned == 'true'\", shell: bash, run: \"true\"}\n",
            1,
        )
        readiness_decoy = readiness_no_op.replace(
            "\njobs:\n", f"\nenv:\n  DECOY: |\n{readiness}\njobs:\n", 1
        )

        mutations = {
            "release no longer needs gates": (
                self.release.replace(release_header, release_header.replace(" profile-required-gates,", "", 1), 1),
                "release job must need profile-required-gates",
            ),
            "release needs a misspelled gates job": (
                self.release.replace(release_header, release_header.replace(
                    "profile-required-gates,", "profile-required-gate,", 1
                ), 1),
                "needs unknown job 'profile-required-gate'",
            ),
            "release runs always": (release_if("if: ${{ always() }}"), "release job must not declare a job-level if"),
            "release runs unless cancelled": (
                release_if("\"if\": \"!cancelled()\""),
                "release job must not declare a job-level if",
            ),
            "release needs redeclared without gates": (
                release_if("needs: [prepare, build-windows, build-linux, build-macos, build-installer]"),
                "duplicate mapping key 'needs'",
            ),
            "gates job skipped": (gates_key("if: false"), "disallowed job-level keys ['if']"),
            "gates job skipped by quoted key": (gates_key("'if': false"), "disallowed job-level keys ['if']"),
            "gates job tolerated": (
                gates_key("continue-on-error: true"),
                "disallowed job-level keys ['continue-on-error']",
            ),
            "gates job granted environment": (
                gates_key("environment: stable-release"),
                "disallowed job-level keys ['environment']",
            ),
            "gates job handed a secret": (
                gates_key("env:\n      TOKEN: ${{ secrets.RELEASE_POLICY_READ_TOKEN }}"),
                "profile-required-gates must not reference a secret",
            ),
            "gates job granted write": (
                gates_permissions_as("permissions:\n      contents: write"),
                "permissions must be an explicit read-only mapping",
            ),
            "gates job granted write-all": (
                gates_permissions_as("permissions: write-all"),
                "permissions must be an explicit read-only mapping",
            ),
            "gates job granted write by flow mapping": (
                gates_permissions_as("permissions: {contents: write}"),
                "permissions must be an explicit read-only mapping",
            ),
            "gates checkout retargeted": (
                replace_in(checkout, "ref: ${{ github.sha }}", "ref: Working"),
                "must check out the exact candidate commit",
            ),
            "gates Required CI dropped": (self.release.replace(required_ci, "", 1), "must run exactly the steps"),
            "gates Required CI suppressed by || true": (
                self.release.replace(
                    required_ci, suppress_run_command(required_ci).replace(" || echo ignored", " || true"), 1
                ),
                "Required CI check must be the exact unconditional fail-closed verifier",
            ),
            "gates Required CI suppressed by || :": (
                self.release.replace(
                    required_ci, suppress_run_command(required_ci).replace(" || echo ignored", " || :"), 1
                ),
                "Required CI check must be the exact unconditional fail-closed verifier",
            ),
            "gates Required CI suppressed by echo": (
                self.release.replace(required_ci, suppress_run_command(required_ci), 1),
                "Required CI check must be the exact unconditional fail-closed verifier",
            ),
            "gates Required CI without errexit": (
                replace_in(required_ci, "set -euo pipefail", "set +e"),
                "Required CI check must be the exact unconditional fail-closed verifier",
            ),
            "gates Required CI tolerated": (
                self.release.replace(required_ci, inject_before_run(required_ci, "      continue-on-error: true"), 1),
                "Required CI check must be the exact unconditional fail-closed verifier",
            ),
            "gates Required CI made conditional": (
                self.release.replace(required_ci, inject_before_run(required_ci, "      if: false"), 1),
                "Required CI check must be the exact unconditional fail-closed verifier",
            ),
            "gates Required CI checks another commit": (
                replace_in(required_ci, "TARGET_SHA: ${{ github.sha }}", "TARGET_SHA: ${{ github.event.before }}"),
                "Required CI check must be the exact unconditional fail-closed verifier",
            ),
            "readiness gate reads an undeclared output": (
                replace_in(readiness, "needs.prepare.outputs.version", "needs.prepare.outputs.release_version"),
                "references undeclared needs.prepare.outputs.release_version",
            ),
            "readiness gate tolerated": (
                self.release.replace(readiness, inject_before_run(readiness, "      continue-on-error: true"), 1),
                "readiness gate must be the exact versioned-only bash step",
            ),
            "readiness run replaced by a flow-mapping no-op": (
                readiness_no_op,
                "readiness gate must be the exact versioned-only bash step",
            ),
            "readiness run replaced behind a block-scalar decoy": (
                readiness_decoy,
                "readiness gate must be the exact versioned-only bash step",
            ),
            "readiness run exits 0 before validating": (
                replace_in(readiness, "        if [[", "        exit 0\n        if [["),
                "readiness gate must be the exact versioned-only bash step",
            ),
            "workflow-level BASH_ENV sourced by every gates step": (
                workflow_key("env:\n  BASH_ENV: .github/exit0.sh\n"),
                "workflow-level keys ['env']",
            ),
            "workflow-level defaults re-root every gates step": (
                workflow_key("defaults:\n  run:\n    working-directory: decoy\n"),
                "workflow-level keys ['defaults']",
            ),
            "fuzz closure dropped": (self.release.replace(fuzz, "", 1), "must run exactly the steps"),
            "fuzz closure suppressed": (
                self.release.replace(fuzz, suppress_run_command(fuzz).replace(" || echo ignored", " || true"), 1),
                "must run the unconditional SEC-120 closure check",
            ),
            "fuzz closure made conditional": (
                self.release.replace(
                    fuzz, inject_before_run(fuzz, "      if: needs.prepare.outputs.is_versioned == 'true'"), 1
                ),
                "must run the unconditional SEC-120 closure check",
            ),
            "readiness gate moved back into release": (
                move_into_release(readiness),
                f"{PROFILE_GATES_READINESS_STEP!r} belongs to profile-required-gates, not release",
            ),
            "qualification dropped": (self.release.replace(qualify, "", 1), "must run exactly the steps"),
            "qualification suppressed": (
                self.release.replace(qualify, suppress_run_command(qualify).replace(" || echo ignored", " || true"), 1),
                "exact versioned-only release qualification step",
            ),
            "qualification tolerated": (
                self.release.replace(qualify, inject_before_run(qualify, "      continue-on-error: true"), 1),
                "exact versioned-only release qualification step",
            ),
            "qualification checks another commit": (
                replace_in(qualify, "CANDIDATE_SHA: ${{ github.sha }}", "CANDIDATE_SHA: ${{ github.event.before }}"),
                "exact versioned-only release qualification step",
            ),
            "qualification stage swapped": (
                replace_in(qualify, "stage=predecessor", "stage=stable-v1"),
                "exact versioned-only release qualification step",
            ),
            "qualification report not retained": (
                replace_in(report, "retention-days: 90", "retention-days: 1"),
                "retain the release qualification report for 90 days",
            ),
            "fuzz closure moved back into release": (
                move_into_release(fuzz),
                f"{PROFILE_GATES_FUZZ_STEP!r} belongs to profile-required-gates, not release",
            ),
        }
        for label, (mutated, expected) in mutations.items():
            with self.subTest(mutation=label):
                self.assertNotEqual(mutated, self.release, "mutation fixture did not alter YAML")
                errors = versioned_publication_gate_errors(mutated)
                self.assertTrue(any(expected in error for error in errors), f"{label}: {errors}")

    def test_installer_pipeline_mutations_are_detected_at_nested_indent(self) -> None:
        for path, workflow in ((BUILD_WORKFLOW, self.build), (RELEASE_WORKFLOW, self.release)):
            with self.subTest(workflow=path.name):
                installer = named_step(workflow, "Launch staged executable")
                unsafe = installer.replace("          set -o pipefail\n", "", 1)
                self.assertEqual(unprotected_tee_steps(unsafe), ["Launch staged executable"])

    def test_installer_builds_every_registered_contract_test(self) -> None:
        # Both workflows run every registered installer test with --no-tests=error,
        # so an executable left out of either build step fails that job.
        for workflow in (self.build, self.release):
            build_step = named_step(workflow, "Build SparkInstaller and registered contract tests")
            for target in (
                "SparkInstallerGitTests",
                "SparkInstallerInstallStateTests",
                "SparkInstallerTransactionTests",
                "SparkBuildProcessRunnerTests",
                "SparkBuildDownloaderTests",
            ):
                with self.subTest(target=target):
                    self.assertIn(target, build_step)

    def test_generated_documentation_requires_the_captured_status_to_exit(self) -> None:
        generated_docs = named_step(
            self.build,
            "Verify all generated documentation and statistics",
        )
        unsafe, replacements = re.subn(
            r'(?m)^\s*exit\s+"\$status"\s*$',
            "",
            generated_docs,
            count=1,
        )
        self.assertEqual(replacements, 1)
        self.assertEqual(
            unprotected_tee_steps(unsafe),
            ["Verify all generated documentation and statistics"],
        )

    def test_sanitizer_lane_makes_undefined_behavior_fatal(self) -> None:
        self.assertGreaterEqual(self.build.count("-fno-sanitize-recover=undefined"), 2)
        self.assertIn("UBSAN_OPTIONS: print_stacktrace=1:halt_on_error=1", self.build)
        self.assertIn("ASAN_OPTIONS: detect_leaks=1:halt_on_error=1", self.build)

    def test_asan_lane_has_no_recoverable_or_suppressed_ubsan_check(self) -> None:
        # OD-23's alignment recovery and libstdc++ basic_string suppressions were
        # removed on 2026-09-28 once the AngelScript patch aligned value objects on
        # the script stack. Every UBSan check in the lane is fatal again; a returning
        # -fsanitize-recover=, UBSan suppressions file or UBSAN_OPTIONS suffix fails here.
        asan_start = self.build.index("build-linux-asan:")
        asan_section = self.build[asan_start : self.build.index("\n  build-", asan_start + 1)]
        self.assertEqual(re.findall(r"-fsanitize-recover=[^\s\"]+", asan_section), [])
        ubsan_options = re.findall(r"(?m)^\s*UBSAN_OPTIONS:\s*(\S+)\s*$", asan_section)
        self.assertEqual(ubsan_options, ["print_stacktrace=1:halt_on_error=1"])
        self.assertFalse((REPO_ROOT / "Tests" / "ubsan_suppressions.txt").exists())

    def test_sanitizer_runner_owns_private_runtime_log_prefix(self) -> None:
        self.assertEqual(self.build.count('--evidence-root "${{ runner.temp }}"'), 3)
        self.assertIn("--runtime-env ASAN_OPTIONS", self.build)
        self.assertIn("--runtime-env TSAN_OPTIONS", self.build)
        self.assertNotIn("--runtime-log-prefix", self.build)
        self.assertNotRegex(self.build, r"(?:ASAN|TSAN|MSAN)_OPTIONS:.*log_path=")

    def test_every_validate_all_check_is_fail_closed_in_a_required_job(self) -> None:
        validate_all = VALIDATE_ALL.read_text(encoding="utf-8")
        self.assertEqual(validate_all_ci_coverage_errors(parse_workflow_yaml(self.build), validate_all), [])

    def test_validate_all_ci_coverage_rejects_removed_or_suppressed_checks(self) -> None:
        baseline = parse_workflow_yaml(self.build)
        validate_all = VALIDATE_ALL.read_text(encoding="utf-8")
        command = VALIDATE_ALL_REQUIRED_INVOCATIONS["check-wiring.sh"][1]

        def wiring_step(document):
            return next(
                step
                for step in document["jobs"]["validate-ci-tools"]["steps"]
                if isinstance(step.get("run"), str) and command in step["run"]
            )

        def mutate(change):
            document = copy.deepcopy(baseline)
            change(document)
            return validate_all_ci_coverage_errors(document, validate_all)

        cases = (
            (
                lambda document: document["jobs"]["validate-ci-tools"]["steps"].remove(wiring_step(document)),
                "has 0 steps running exactly",
            ),
            (
                lambda document: wiring_step(document).update({"run": command + " || true"}),
                "has 0 steps running exactly",
            ),
            (lambda document: wiring_step(document).update({"continue-on-error": True}), "declares continue-on-error"),
            (lambda document: wiring_step(document).update({"if": "false"}), "declares if"),
            (
                lambda document: wiring_step(document).update({"run": "set +e\n" + command}),
                "disables errexit",
            ),
            (
                lambda document: document["jobs"]["validate-ci-tools"].update({"continue-on-error": True}),
                "declares continue-on-error",
            ),
            (
                lambda document: wiring_step(document).update({"shell": "bash {0}", "run": command + "\ntrue"}),
                "without errexit",
            ),
            (lambda document: wiring_step(document).update({"shell": "pwsh"}), "without errexit"),
            (
                lambda document: document["jobs"]["validate-ci-tools"].update(
                    {"defaults": {"run": {"shell": "bash --noprofile --norc {0}"}}}
                ),
                "job defaults.run.shell uses shell",
            ),
            (
                lambda document: document.update({"defaults": {"run": {"shell": "sh {0}"}}}),
                "workflow defaults.run.shell uses shell",
            ),
        )
        for change, message in cases:
            with self.subTest(message=message):
                errors = mutate(change)
                self.assertTrue(any(message in error for error in errors), errors)

        unlisted = validate_all.replace(
            'run_check "System Wiring"',
            'run_check "Unlisted Probe"               "check-unlisted-probe.sh"\nrun_check "System Wiring"',
        )
        self.assertIn(
            "check-unlisted-probe.sh is neither invoked by a required job nor listed advisory",
            validate_all_ci_coverage_errors(baseline, unlisted),
        )
        dropped = validate_all.replace('run_check "System Wiring"                "check-wiring.sh"\n', "")
        self.assertNotEqual(dropped, validate_all)
        self.assertIn(
            "check-wiring.sh is no longer run by validate-all.sh; remove its CI coverage entry",
            validate_all_ci_coverage_errors(baseline, dropped),
        )

    def test_errexit_shell_classification(self) -> None:
        for shell in ("bash", "sh", "bash -eo pipefail {0}", "bash --noprofile --norc -e {0}", "/bin/sh -ex {0}"):
            with self.subTest(shell=shell):
                self.assertTrue(shell_is_errexit(shell))
        for shell in ("bash {0}", "bash --noprofile --norc -o pipefail {0}", "pwsh", "python", "cmd", "", None):
            with self.subTest(shell=shell):
                self.assertFalse(shell_is_errexit(shell))

    def test_reproducibility_windows_compares_two_clean_shipping_trees(self) -> None:
        self.assertEqual(reproducibility_windows_errors(parse_workflow_yaml(self.build)), [])

    def test_reproducibility_windows_contract_rejects_each_regression(self) -> None:
        baseline = parse_workflow_yaml(self.build)

        def job(jobs: dict) -> dict:
            return jobs[REPRODUCIBILITY_JOB]

        def step(jobs: dict, prefix: str) -> dict:
            matches = [s for s in job(jobs)["steps"] if str(s.get("name", "")).startswith(prefix)]
            assert len(matches) == 1, prefix
            return matches[0]

        def edit_run(prefix: str, old: str, new: str):
            def change(jobs: dict) -> None:
                target = step(jobs, prefix)
                assert old in target["run"], (prefix, old)
                target["run"] = target["run"].replace(old, new)

            return change

        cases = (
            (lambda jobs: jobs.pop(REPRODUCIBILITY_JOB), "job is missing"),
            (lambda jobs: job(jobs).pop("continue-on-error"), "continue-on-error: true"),
            (lambda jobs: job(jobs).update({"name": "reproducibility"}), "does not say advisory"),
            (
                lambda jobs: jobs["required-ci-gate"]["needs"].append(REPRODUCIBILITY_JOB),
                "required-ci-gate dependency",
            ),
            (lambda jobs: job(jobs).update({"if": "github.event_name == 'push'"}), "job-level if"),
            (lambda jobs: job(jobs).update({"runs-on": "ubuntu-24.04"}), "windows-2022"),
            (lambda jobs: job(jobs).pop("timeout-minutes"), "timeout-minutes"),
            (
                lambda jobs: step(jobs, "Checkout the second tree")["with"].update({"path": "tree-a"}),
                "two trees at distinct paths",
            ),
            (
                lambda jobs: job(jobs)["steps"].remove(step(jobs, "Checkout the second tree")),
                "two trees at distinct paths",
            ),
            (
                lambda jobs: step(jobs, "Checkout the first tree")["with"].pop("submodules"),
                "submodules recursively",
            ),
            (
                edit_run("Build and stage Shipping in the second tree", "--preset windows-shipping 2>&1",
                         "--preset windows-release 2>&1"),
                "'cmake --preset windows-shipping'",
            ),
            (
                edit_run("Build and stage Shipping in the first tree", "set -euo pipefail", "set -uo pipefail"),
                "'set -euo pipefail'",
            ),
            (
                edit_run("Build and stage Shipping in the first tree", 'mv "$source_tree" "$canonical_tree"',
                         'cp -r "$source_tree" "$canonical_tree"'),
                "'mv \"$source_tree\"",
            ),
            (
                edit_run("Build and stage Shipping in the second tree", 'cd "$canonical_tree"',
                         'cd "$source_tree"'),
                "'cd \"$canonical_tree\"'",
            ),
            (
                edit_run("Build and stage Shipping in the first tree", "trap restore_tree EXIT", "true"),
                "'trap restore_tree EXIT'",
            ),
            (
                edit_run("Build and stage Shipping in the first tree",
                         'restore_tree() { cd "$physical_parent" && mv "$canonical_tree" "$source_tree"; }',
                         'restore_tree() { true; }'),
                "'restore_tree()",
            ),
            (
                edit_run("Build and stage Shipping in the second tree",
                         '\nrestore_tree\n', '\ntrue\n'),
                "'\\nrestore_tree\\n'",
            ),
            (
                edit_run("Build and stage Shipping in the second tree", "reproducibility-stage-b",
                         "reproducibility-stage-a"),
                "same prefix",
            ),
            (
                edit_run("Build and stage Shipping in the first tree", "cmake --install", "echo cmake --install"),
                "does not install",
            ),
            (
                edit_run("Build and stage Shipping in the first tree", "set -euo pipefail\n",
                         "set -euo pipefail\nexport CMAKE_CXX_COMPILER_LAUNCHER=sccache\n"),
                "compiler cache",
            ),
            (
                edit_run("Compare the two Shipping builds", "manifest reproducibility-stage-b",
                         "manifest reproducibility-stage-a"),
                "manifest of each staged tree",
            ),
            (
                edit_run("Compare the two Shipping builds", "--second-manifest reproducibility/manifest-b.json",
                         "--second-manifest reproducibility/manifest-a.json"),
                "does not compare the two manifests",
            ),
            (
                edit_run("Compare the two Shipping builds", REPRODUCIBILITY_DIAGNOSTICS,
                         ".github/scripts/unrelated.py"),
                "does not compare the two manifests",
            ),
            (
                edit_run("Compare the two Shipping builds", "--second-manifest", "--first-manifest"),
                "does not compare the two manifests",
            ),
            (
                edit_run("Compare the two Shipping builds", "--report reproducibility/report.json",
                         "--report reproducibility/report.json || true"),
                "suppresses a failure",
            ),
            (
                lambda jobs: step(jobs, "Compare the two Shipping builds").update({"continue-on-error": True}),
                "declares continue-on-error",
            ),
            (
                lambda jobs: step(jobs, "Compare the two Shipping builds").update({"if": "success()"}),
                "is conditional",
            ),
            (lambda jobs: step(jobs, "Upload reproducibility evidence").pop("if"), "upload its evidence"),
            (
                lambda jobs: step(jobs, "Upload reproducibility evidence")["with"].update(
                    {"if-no-files-found": "ignore"}
                ),
                "upload its evidence",
            ),
        )
        for index, (change, expected) in enumerate(cases):
            document = copy.deepcopy(baseline)
            change(document["jobs"])
            errors = reproducibility_windows_errors(document)
            with self.subTest(case=index, expected=expected):
                self.assertTrue(any(expected in error for error in errors), errors)

    def test_advisory_ci_lanes_are_fail_closed_and_outside_the_gate(self) -> None:
        self.assertEqual(advisory_ci_lane_errors(parse_workflow_yaml(self.build), self.tests_cmake), [])

    def test_advisory_ci_lane_test_names_need_a_live_registration(self) -> None:
        document = parse_workflow_yaml(self.build)
        commented = self.tests_cmake.replace("add_test(NAME NetworkSecurity_", "# add_test(NAME NetworkSecurity_")
        self.assertNotEqual(commented, self.tests_cmake)
        errors = advisory_ci_lane_errors(document, commented)
        self.assertTrue(any("names NetworkSecurity_" in error for error in errors), errors)

    def test_advisory_ci_lane_selectors_must_name_real_tests(self) -> None:
        baseline = parse_workflow_yaml(self.build)
        for old, new, fake in (
            ("-R '^MMOIntegratedWorld_TwoClientSessionGate$'", "-R 'MMOAccount_|MMO320_NoDemoIdentityGate'",
             "MMOAccount_"),
            ("SPARK_TEST_NAME_PREFIX=MMOWorld_", "SPARK_TEST_NAME_PREFIX=MMOFakeFamily_", "MMOFakeFamily_"),
        ):
            with self.subTest(fake=fake):
                document = copy.deepcopy(baseline)
                for step in document["jobs"]["module-MMO-integration"]["steps"]:
                    if old in str(step.get("run", "")):
                        step["run"] = step["run"].replace(old, new)
                errors = advisory_ci_lane_errors(document, self.tests_cmake)
                self.assertTrue(any(f"selects {fake}" in error for error in errors), errors)

    def test_advisory_ci_lane_contract_rejects_each_regression(self) -> None:
        baseline = parse_workflow_yaml(self.build)

        def step_with(jobs: dict, job_id: str, fragment: str) -> dict:
            matches = [s for s in jobs[job_id]["steps"] if fragment in str(s.get("run", ""))]
            self.assertTrue(matches, (job_id, fragment))
            return matches[0]

        def edit_run(job_id: str, old: str, new: str):
            def change(jobs: dict) -> None:
                step_with(jobs, job_id, old)
                for target in jobs[job_id]["steps"]:
                    if old in str(target.get("run", "")):
                        target["run"] = target["run"].replace(old, new)

            return change

        cases = (
            (lambda jobs: jobs.pop("module-RTS"), "module-RTS job is missing"),
            (lambda jobs: jobs["persistence-integration"].pop("continue-on-error"), "continue-on-error"),
            (lambda jobs: jobs["terrafront-recovery"].update({"name": "Terrafront recovery"}), "does not say advisory"),
            (lambda jobs: jobs["module-ARPG"].update({"if": "false"}), "job-level if"),
            (lambda jobs: jobs["required-ci-gate"]["needs"].append("module-Racing"), "required-ci-gate dependency"),
            (lambda jobs: jobs["module-RTS"].update({"timeout-minutes": 30}), "does not exceed"),
            (lambda jobs: jobs["module-RPG"].update({"timeout-minutes": 15}), "does not exceed"),
            (edit_run("scripting-integration", "-L '^scripting-integration$'", "-L '^scripting$'"),
             "-L '^scripting-integration$'"),
            (edit_run("prototype-module-kit", "--no-tests=error", "--output-on-failure"), "--no-tests=error"),
            (edit_run("module-FPS-package-windows", "len(names) != 3", "len(names) != 0"), "len(names) != 3"),
            (edit_run("module-FPS-package-windows", "windows-shipping -DBUILD_TESTS=ON",
                      "windows-shipping -DBUILD_TESTS=OFF"), "-DBUILD_TESTS=ON"),
            (edit_run("module-FPS-multiplayer", "SPARK_TEST_NAME_PREFIX=FPSMultiplayerProduction_",
                      "SPARK_TEST_NAME_PREFIX=FPSMultiplayer_"), "FPSMultiplayerProduction_"),
            (edit_run("module-MMO-integration", "SPARK_TEST_EXPECT_COUNT=22", "SPARK_TEST_EXPECT_COUNT=21"),
             "SPARK_TEST_EXPECT_COUNT=22"),
            (edit_run("module-MMO-integration", "SPARK_TEST_NAME_PREFIX=MMOWorld_",
                      "SPARK_TEST_NAME_PREFIX=MMOAccount_"), "MMOAccount_"),
            (edit_run("module-MMO-integration", "-R '^MMOIntegratedWorld_TwoClientSessionGate$'",
                      "-R 'MMO320_NoDemoIdentityGate'"), "MMO320_NoDemoIdentityGate"),
            (edit_run("module-Platformer", "-DSPARK_ENABLE_MODULE_PACKAGE_RUNS=ON",
                      "-DSPARK_ENABLE_MODULE_PACKAGE_RUNS=OFF"), "-DSPARK_ENABLE_MODULE_PACKAGE_RUNS=ON"),
            (edit_run("package-consumer-linux", "linux-gcc-release", "linux-shipping"), "Shipping preset"),
            (edit_run("terrafront-migration", "--output-on-failure 2>&1", "--output-on-failure 2>&1 || true #"),
             "suppresses failure"),
            (lambda jobs: jobs["module-OpenWorld"]["steps"][0].update({"continue-on-error": True}),
             "suppresses failure"),
            (edit_run("networking-disabled-contract", "-DBUILD_TESTS=ON -DENABLE_NETWORKING=OFF",
                      "-DBUILD_TESTS=ON -DENABLE_NETWORKING=ON"), "-DENABLE_NETWORKING=OFF"),
            (edit_run("networking-disabled-contract", "--target SparkNetworkingDisabledCompileContract",
                      "--target SparkTests"), "--target SparkNetworkingDisabledCompileContract"),
            (edit_run("networking-disabled-contract", "-R '^SparkNetworkingDisabledCompileContract$'",
                      "-R 'Contract'"), "SparkNetworkingDisabledCompileContract$"),
            (lambda jobs: jobs["required-ci-gate"]["needs"].append("networking-disabled-contract"),
             "required-ci-gate dependency"),
            (lambda jobs: jobs["terrafront-recovery"]["steps"].clear(), "TerrafrontRestart_"),
        )
        for mutate, expected in cases:
            with self.subTest(expected=expected):
                document = copy.deepcopy(baseline)
                mutate(document["jobs"])
                errors = advisory_ci_lane_errors(document, self.tests_cmake)
                self.assertTrue(any(expected in error for error in errors), (expected, errors))

    def test_mingw_wine_lane_is_manual_advisory_and_labeled_experimental(self) -> None:
        self.assertEqual(experimental_mingw_lane_errors(parse_workflow_yaml(self.build)), [])

    def test_mingw_wine_lane_contract_rejects_each_property_regression(self) -> None:
        baseline = parse_workflow_yaml(self.build)
        self.assertNotIn(MINGW_WINE_JOB, REQUIRED_CI_JOBS)

        def mutate(change):
            document = copy.deepcopy(baseline)
            change(document["jobs"])
            return experimental_mingw_lane_errors(document)

        cases = (
            (lambda jobs: jobs[MINGW_WINE_JOB].pop("if", None), "is not workflow_dispatch-only"),
            (lambda jobs: jobs[MINGW_WINE_JOB].update({"if": "always()"}), "is not workflow_dispatch-only"),
            (lambda jobs: jobs[MINGW_WINE_JOB].pop("continue-on-error", None), "continue-on-error: true"),
            (
                lambda jobs: jobs[MINGW_WINE_JOB].update({"continue-on-error": False}),
                "continue-on-error: true",
            ),
            (lambda jobs: jobs[MINGW_WINE_JOB].pop("name", None), "does not say experimental"),
            (
                lambda jobs: jobs[MINGW_WINE_JOB].update({"name": "build-linux-mingw-wine"}),
                "does not say experimental",
            ),
            (
                lambda jobs: jobs["required-ci-gate"]["needs"].append(MINGW_WINE_JOB),
                "is a required-ci-gate dependency",
            ),
            (
                lambda jobs: [
                    step["env"].update(
                        {
                            "EXPECTED_REQUIRED_JOBS_JSON": json.dumps(
                                [*REQUIRED_CI_JOBS, MINGW_WINE_JOB], separators=(",", ":")
                            )
                        }
                    )
                    for step in jobs["required-ci-gate"]["steps"]
                    if isinstance(step.get("env"), dict) and "EXPECTED_REQUIRED_JOBS_JSON" in step["env"]
                ],
                "is in EXPECTED_REQUIRED_JOBS_JSON",
            ),
        )
        for change, message in cases:
            with self.subTest(message=message):
                errors = mutate(change)
                self.assertTrue(any(message in error for error in errors), errors)

    def _experimental_workflows(self) -> dict[str, dict]:
        return {
            ".github/workflows/build.yml": parse_workflow_yaml(self.build),
            ".github/workflows/release.yml": parse_workflow_yaml(self.release),
        }

    def test_experimental_module_lifecycle_is_advisory_excluded_and_never_stable(self) -> None:
        self.assertNotIn(EXPERIMENTAL_MODULE_JOB, REQUIRED_CI_JOBS)
        self.assertEqual(experimental_module_lifecycle_errors(self._experimental_workflows(), self.tests_cmake), [])

    def test_experimental_module_lifecycle_contract_rejects_each_regression(self) -> None:
        baseline = self._experimental_workflows()
        build_key = ".github/workflows/build.yml"
        release_key = ".github/workflows/release.yml"

        def lane_steps(jobs):
            return jobs[EXPERIMENTAL_MODULE_JOB]["steps"]

        def strip_exclusion(document, job_key):
            for step in document["jobs"][job_key]["steps"]:
                if isinstance(step.get("run"), str):
                    step["run"] = step["run"].replace(EXPERIMENTAL_MODULE_EXCLUDE, "")

        def set_gate_inventory(jobs):
            for step in jobs["required-ci-gate"]["steps"]:
                if isinstance(step.get("env"), dict) and "EXPECTED_REQUIRED_JOBS_JSON" in step["env"]:
                    step["env"]["EXPECTED_REQUIRED_JOBS_JSON"] = json.dumps(
                        [*REQUIRED_CI_JOBS, EXPERIMENTAL_MODULE_JOB], separators=(",", ":")
                    )

        workflow_cases = (
            (lambda docs: docs[build_key]["jobs"].pop(EXPERIMENTAL_MODULE_JOB), "job is missing"),
            (
                lambda docs: docs[build_key]["jobs"][EXPERIMENTAL_MODULE_JOB].pop("continue-on-error"),
                "continue-on-error: true",
            ),
            (
                lambda docs: docs[build_key]["jobs"][EXPERIMENTAL_MODULE_JOB].update({"name": "Experimental"}),
                "does not say advisory",
            ),
            (
                lambda docs: docs[build_key]["jobs"]["required-ci-gate"]["needs"].append(EXPERIMENTAL_MODULE_JOB),
                "is a required-ci-gate dependency",
            ),
            (lambda docs: set_gate_inventory(docs[build_key]["jobs"]), "is in EXPECTED_REQUIRED_JOBS_JSON"),
            (
                lambda docs: docs[build_key]["jobs"]["module-evidence"]["needs"].append(EXPERIMENTAL_MODULE_JOB),
                "depends on the advisory",
            ),
            (
                lambda docs: [
                    step.update({"run": step["run"].replace("--output-junit", "--output-log")})
                    for step in lane_steps(docs[build_key]["jobs"])
                    if isinstance(step.get("run"), str)
                ],
                "label with JUnit",
            ),
            (
                lambda docs: [
                    step.pop("if", None)
                    for step in lane_steps(docs[build_key]["jobs"])
                    if str(step.get("uses") or "").startswith("actions/upload-artifact@")
                ],
                "publish its JUnit on failure",
            ),
            (lambda docs: strip_exclusion(docs[build_key], "build-linux-gcc"), "build-linux-gcc full ctest"),
            (lambda docs: strip_exclusion(docs[build_key], "build-linux-clang"), "build-linux-clang full ctest"),
            (lambda docs: strip_exclusion(docs[release_key], "build-linux"), "build-linux full ctest"),
        )
        for change, message in workflow_cases:
            with self.subTest(message=message):
                documents = copy.deepcopy(baseline)
                change(documents)
                errors = experimental_module_lifecycle_errors(documents, self.tests_cmake)
                self.assertTrue(any(message in error for error in errors), errors)

        label_line = 'LABELS "experimental-modules;prototype"'
        self.assertIn(label_line, self.tests_cmake)
        cmake_cases = (
            (self.tests_cmake.replace(label_line, 'LABELS "experimental-modules;stable-v1;linux"'), "stable label"),
            (self.tests_cmake.replace(label_line, 'LABELS "experimental-modules;module-profile"'), "stable label"),
            (self.tests_cmake.replace(label_line, 'LABELS "prototype;integration;linux"'), "does not carry"),
            (
                self.tests_cmake.replace(label_line, 'LABELS "experimental-modules;prototype;integration"'),
                "generic lane label",
            ),
            (self.tests_cmake.replace(label_line, 'LABELS "experimental-modules;prototype;linux"'), "generic lane label"),
            (
                self.tests_cmake.replace(
                    'LABELS "nullrhi-headless;stable-v1;unit"', 'LABELS "nullrhi-headless;experimental-modules;unit"', 1
                ),
                "reserved for RDY-015",
            ),
            (self.tests_cmake.replace(EXPERIMENTAL_MODULE_TEST_PREFIX, "PrototypeLifecycle_"), "registers no"),
        )
        for mutated, message in cmake_cases:
            with self.subTest(message=message):
                self.assertNotEqual(mutated, self.tests_cmake)
                errors = experimental_module_lifecycle_errors(baseline, mutated)
                self.assertTrue(any(message in error for error in errors), errors)

    def _golden_inputs(self) -> tuple[dict, dict]:
        return parse_workflow_yaml(self.build), json.loads(GOLDEN_MANIFEST.read_text(encoding="utf-8"))

    def test_golden_linux_is_the_single_mesa_pinned_comparison(self) -> None:
        # Advisory until its first hosted pass; promotion flips GOLDEN_LINUX_REQUIRED.
        self.assertFalse(GOLDEN_LINUX_REQUIRED)
        self.assertNotIn(GOLDEN_LINUX_JOB, REQUIRED_CI_JOBS)
        document, manifest = self._golden_inputs()
        self.assertEqual(golden_linux_errors(document, self.tests_cmake, manifest), [])

    def test_golden_linux_contract_rejects_each_regression(self) -> None:
        baseline, manifest = self._golden_inputs()

        def lane_steps(document):
            return document["jobs"][GOLDEN_LINUX_JOB]["steps"]

        def edit_runs(document, old, new):
            for step in lane_steps(document):
                if isinstance(step.get("run"), str):
                    step["run"] = step["run"].replace(old, new)

        def add_exclusion(document, job_key):
            for step in document["jobs"][job_key]["steps"]:
                if step.get("name") == "Run Tests" and isinstance(step.get("run"), str):
                    step["run"] = step["run"].replace(
                        "--output-on-failure", GOLDEN_LINUX_EXCLUDE + " --output-on-failure"
                    )

        cases = (
            (lambda d: d["jobs"].pop(GOLDEN_LINUX_JOB), "job is missing"),
            (lambda d: d["jobs"][GOLDEN_LINUX_JOB].update({"runs-on": "ubuntu-latest"}), "ubuntu-24.04"),
            (lambda d: d["jobs"][GOLDEN_LINUX_JOB].update({"continue-on-error": True}), "job-level continue-on-error"),
            (
                lambda d: d["jobs"][GOLDEN_LINUX_JOB]["env"].update({"SPARK_GOLDEN_MESA_VERSION": "25.3.0-1"}),
                "reviewed on",
            ),
            (lambda d: edit_runs(d, "exit 1", "true"), "Mesa build other than the reviewed one"),
            (lambda d: edit_runs(d, " mesa-vulkan-drivers; do", "; do"), "Mesa build other than the reviewed one"),
            (lambda d: edit_runs(d, "grep -Fq 'EGL found' cmake-configure.log", ""), "headless EGL path"),
            (lambda d: edit_runs(d, "--output-junit golden-junit.xml", ""), "exactly one ctest step with JUnit"),
            (lambda d: edit_runs(d, "--output-on-failure --no-tests=error", "--output-on-failure"), "--no-tests=error"),
            (lambda d: edit_runs(d, '"VulkanGoldenTests"]', "]"), "every golden CTest entry is registered"),
            (lambda d: lane_steps(d).reverse(), "Mesa pin before comparing"),
            (
                lambda d: [
                    s.update({"continue-on-error": True}) for s in lane_steps(d) if "golden-junit.xml" in str(s.get("run"))
                ],
                "declares continue-on-error",
            ),
            (
                lambda d: [s.pop("if", None) for s in lane_steps(d) if str(s.get("uses", "")).startswith("actions/upload")],
                "on failure (if: always())",
            ),
            (lambda d: d["jobs"][GOLDEN_LINUX_JOB].update({"if": "github.event_name == 'push'"}), "job-level if"),
            (
                lambda d: d["jobs"]["required-ci-gate"]["needs"].append(GOLDEN_LINUX_JOB),
                "required-ci-gate dependency before its first hosted pass",
            ),
            (
                lambda d: [
                    step["env"].update(
                        {
                            "EXPECTED_REQUIRED_JOBS_JSON": json.dumps(
                                [*REQUIRED_CI_JOBS, GOLDEN_LINUX_JOB], separators=(",", ":")
                            )
                        }
                    )
                    for step in d["jobs"]["required-ci-gate"]["steps"]
                    if "EXPECTED_REQUIRED_JOBS_JSON" in (step.get("env") or {})
                ],
                "EXPECTED_REQUIRED_JOBS_JSON before its first hosted pass",
            ),
            (lambda d: d["jobs"]["module-evidence"].update({"needs": [GOLDEN_LINUX_JOB]}), "depends on the advisory"),
            (lambda d: add_exclusion(d, "build-linux-gcc"), "build-linux-gcc full ctest run excludes"),
            (lambda d: add_exclusion(d, "build-linux-clang"), "build-linux-clang full ctest run excludes"),
        )
        for change, message in cases:
            with self.subTest(message=message):
                document = copy.deepcopy(baseline)
                change(document)
                errors = golden_linux_errors(document, self.tests_cmake, manifest)
                self.assertTrue(any(message in error for error in errors), errors)

        label_line = 'LABELS "vulkan;vulkan-lavapipe;vulkan-golden;rendering"'
        self.assertIn(label_line, self.tests_cmake)
        mutated = self.tests_cmake.replace(label_line, 'LABELS "vulkan;vulkan-lavapipe;rendering"')
        errors = golden_linux_errors(baseline, mutated, manifest)
        self.assertTrue(any("VulkanGoldenTests with the vulkan-golden label" in error for error in errors), errors)

    def test_release_linux_lane_leaves_goldens_to_the_pinned_lane(self) -> None:
        baseline = parse_workflow_yaml(self.release)
        self.assertEqual(release_linux_golden_errors(baseline), [])

        def edit_runs(document, old, new):
            for step in document["jobs"][RELEASE_LINUX_JOB]["steps"]:
                if isinstance(step.get("run"), str):
                    step["run"] = step["run"].replace(old, new)

        cases = (
            (lambda d: edit_runs(d, " " + GOLDEN_LINUX_EXCLUDE, ""), "ctest run does not exclude"),
            (
                lambda d: edit_runs(d, "SPARK_TEST_EXCLUDE=OpenGLGolden_,VulkanGolden_RHI230_ ", ""),
                "raw SparkTests run does not exclude",
            ),
            (lambda d: edit_runs(d, " vulkan-validationlayers", ""), "does not install vulkan-validationlayers"),
        )
        for change, message in cases:
            with self.subTest(message=message):
                document = copy.deepcopy(baseline)
                change(document)
                self.assertNotEqual(document, baseline, "mutation fixture did not alter the workflow")
                errors = release_linux_golden_errors(document)
                self.assertEqual(len(errors), 1, errors)
                self.assertIn(message, errors[0])

    def test_macos_shipping_leg_is_advisory_and_uses_the_preset(self) -> None:
        baseline = parse_workflow_yaml(self.build)
        self.assertEqual(macos_shipping_leg_errors(baseline), [])

        def edit_runs(document, old, new):
            for step in document["jobs"][MACOS_SHIPPING_JOB]["steps"]:
                if isinstance(step.get("run"), str):
                    step["run"] = step["run"].replace(old, new)

        cases = (
            (lambda d: d["jobs"].pop(MACOS_SHIPPING_JOB), "job is missing"),
            (lambda d: edit_runs(d, "cmake --preset macos-shipping", "cmake -B build/macos-shipping"), "--preset"),
            (lambda d: d["jobs"][MACOS_SHIPPING_JOB].pop("continue-on-error"), "continue-on-error"),
            (lambda d: d["jobs"]["required-ci-gate"]["needs"].append(MACOS_SHIPPING_JOB), "required-ci-gate"),
            (lambda d: edit_runs(d, "--binary stage/bin/SparkEngine", ""), "minimum macOS version"),
        )
        for change, message in cases:
            with self.subTest(message=message):
                document = copy.deepcopy(baseline)
                change(document)
                self.assertNotEqual(document, baseline, "mutation fixture did not alter the workflow")
                errors = macos_shipping_leg_errors(document)
                self.assertEqual(len(errors), 1, errors)
                self.assertIn(message, errors[0])

    def test_msan_uses_large_stack_origin_runtime_and_full_history(self) -> None:
        # LLVM 18 aborted run 52220814663 at 2^20 allocation sites. Level 1
        # still uses the same table and loses intermediate store diagnostics.
        job = yaml.load(self.build, Loader=UniqueKeyLoader)["jobs"]["build-linux-msan"]
        major = int(job["env"]["LLVM_VERSION"].split(".")[0])
        self.assertGreaterEqual(major, 19)
        commands = {step["id"]: step["run"] for step in job["steps"] if "id" in step and "run" in step}
        self.assertIn(f"libclang-rt-{major}-dev", commands["install-deps"])
        for name in ("runtime-build", "configure"):
            self.assertIn(f"-DCMAKE_C_COMPILER=clang-{major}", commands[name])
            self.assertIn(f"-DCMAKE_CXX_COMPILER=clang++-{major}", commands[name])
        for lang in ("C", "CXX"):
            flags = re.findall(rf'-DCMAKE_{lang}_FLAGS="([^"]*)"', commands["configure"])
            self.assertEqual(len(flags), 1)
            self.assertEqual(re.findall(r"-fsanitize-memory-track-origins=\S+", flags[0]),
                             ["-fsanitize-memory-track-origins=2"])
        self.assertIn("__msan::StackOriginDescr", commands["verify-link"])
        self.assertIn("slots < 4194304", commands["verify-link"])

    def test_msan_is_verified_but_remains_optional(self) -> None:
        msan_block = named_step(self.build, "Run Tests under MSan")
        self.assertIn("--runtime-env MSAN_OPTIONS", msan_block)
        self.assertIn("--sanitizer msan", msan_block)

        # The hosted MSan lane cannot make the distro FreeType shared library
        # instrumented.  If the optional ImGui backend is enabled, editor font
        # tests enter that uninstrumented library and produce an incomplete
        # sanitizer run before JUnit can be written.  Keep MSan strict by
        # making the build select ImGui's instrumented-free stb path instead.
        self.assertIn("-DSPARK_IMGUI_ENABLE_FREETYPE=OFF", self.build)
        self.assertIn(
            'option(SPARK_IMGUI_ENABLE_FREETYPE "Enable optional FreeType rasterizer" ON)',
            self.build_imgui,
        )
        self.assertIn(
            "if(SPARK_IMGUI_ENABLE_FREETYPE)\n            find_package(Freetype QUIET)",
            self.build_imgui,
        )
        self.assertIn(
            "else()\n            set(Freetype_FOUND FALSE)",
            self.build_imgui,
        )

    def test_asan_tsan_are_required_msan_is_optional(self) -> None:
        gate_section = self.build[self.build.index("required-ci-gate:"):]
        gate_needs = gate_section[:gate_section.index("runs-on:")]
        self.assertIn("build-linux-asan", gate_needs)
        self.assertIn("build-linux-tsan", gate_needs)
        self.assertNotIn("build-linux-msan", gate_needs)

    def test_msan_has_continue_on_error(self) -> None:
        msan_start = self.build.index("build-linux-msan:")
        next_job = self.build.index("\n  build-", msan_start + 1)
        msan_section = self.build[msan_start:next_job]
        self.assertIn("continue-on-error: true", msan_section)

    def test_asan_does_not_have_continue_on_error(self) -> None:
        asan_start = self.build.index("build-linux-asan:")
        next_job = self.build.index("\n  build-", asan_start + 1)
        asan_section = self.build[asan_start:next_job]
        self.assertNotIn("continue-on-error", asan_section)

    def test_sanitizer_jobs_and_test_processes_have_policy_specific_timeouts(self) -> None:
        for sanitizer, minutes, seconds in (("asan", 90, 1800), ("tsan", 120, 3000)):
            start = self.build.index(f"build-linux-{sanitizer}:")
            next_job = self.build.index("\n  build-", start + 1)
            section = self.build[start:next_job]
            self.assertIn(f"timeout-minutes: {minutes}", section)
            self.assertIn(f"--timeout-seconds {seconds}", section)

        msan_start = self.build.index("build-linux-msan:")
        msan_next_job = self.build.index("\n  build-", msan_start + 1)
        msan_section = self.build[msan_start:msan_next_job]
        self.assertIn("timeout-minutes: 120", msan_section)
        self.assertIn("--timeout-seconds 5400", msan_section)

    def test_required_sanitizers_use_warning_errors_and_exact_provenance(self) -> None:
        for name in ("Run Tests under ASan + UBSan + LSan", "Run Tests under TSan"):
            block = named_step(self.build, name)
            self.assertIn("--warn-is-error --shuffle 123", block)
            self.assertIn('--expected-sha "${{ github.sha }}"', block)
            self.assertIn('--run-id "${{ github.run_id }}"', block)
            self.assertIn('--run-attempt "${{ github.run_attempt }}"', block)
            self.assertIn('--job "${{ github.job }}"', block)

    def test_asan_debug_optimization_preserves_instrumentation(self) -> None:
        document = parse_workflow_yaml(self.build)
        self.assertEqual(asan_configure_errors(document), [])
        for step in document["jobs"]["build-linux-asan"]["steps"]:
            if step.get("name") == "Configure CMake (ASan + UBSan + LSan)":
                step["run"] = step["run"].replace("-DCMAKE_CXX_FLAGS_DEBUG=", "-DCMAKE_CXX_FLAGS_DEBUG:STRING=")
        self.assertEqual(asan_configure_errors(document), [])

    def test_asan_configure_rejects_missing_or_overridden_checks(self) -> None:
        mutations = (
            ('-DCMAKE_CXX_FLAGS_DEBUG="-g -Og"', ''),
            ('-DCMAKE_C_FLAGS_DEBUG="-g -Og"', '-DCMAKE_C_FLAGS_DEBUG="-g -Og -DNDEBUG"'),
            ('-DCMAKE_BUILD_TYPE=Debug', '-DCMAKE_BUILD_TYPE=Release'),
            ('-DSPARK_LIFECYCLE_TEST_HOOKS=ON', '-DSPARK_LIFECYCLE_TEST_HOOKS=OFF'),
            ('-fno-sanitize-recover=undefined', ''),
            ('-fno-omit-frame-pointer', ''),
            ('-DCMAKE_CXX_FLAGS_DEBUG="-g -Og"',
             '-DCMAKE_CXX_FLAGS_DEBUG="-g -Og" -DCMAKE_CXX_FLAGS_DEBUG="-g"'),
        )
        for old, new in mutations:
            with self.subTest(mutation=old):
                document = parse_workflow_yaml(self.build)
                for step in document["jobs"]["build-linux-asan"]["steps"]:
                    if step.get("name") == "Configure CMake (ASan + UBSan + LSan)":
                        self.assertIn(old, step["run"])
                        step["run"] = step["run"].replace(old, new)
                self.assertTrue(asan_configure_errors(document))

    def test_exact_commit_aggregation_requires_asan_and_tsan(self) -> None:
        aggregate = self.build[self.build.index("aggregate-test-stats:") :]
        aggregate = aggregate[: aggregate.index("report-ci-errors:")]
        self.assertIn("- build-linux-asan", aggregate)
        self.assertIn("- build-linux-tsan", aggregate)
        self.assertIn("--expected-lane linux-asan", aggregate)
        self.assertIn("--expected-lane linux-tsan", aggregate)
        self.assertIn("name: test-results-linux-asan", self.build)
        self.assertIn("name: test-results-linux-tsan", self.build)
        ratchet = json.loads(TEST_COUNT_RATCHET.read_text(encoding="utf-8"))
        self.assertIn("linux-asan", ratchet["lanes"])
        self.assertIn("linux-tsan", ratchet["lanes"])
        self.assertGreaterEqual(ratchet["lanes"]["linux-asan"]["minimumExecuted"], 1)
        self.assertGreaterEqual(ratchet["lanes"]["linux-tsan"]["minimumExecuted"], 1)
        expected_lanes = set(re.findall(r"--expected-lane ([A-Za-z0-9._-]+)", aggregate))
        self.assertEqual(expected_lanes, set(ratchet["lanes"]))

    def test_sanitizer_exact_commit_artifacts_survive_test_failure(self) -> None:
        for job_id, step_name in (
            ("build-linux-asan", "Upload ASan exact-commit test evidence"),
            ("build-linux-tsan", "Upload TSan exact-commit test evidence"),
        ):
            with self.subTest(job_id=job_id):
                job = yaml_section(self.build, job_id, indent=2)
                upload = named_step(job, step_name)
                self.assertEqual(
                    re.search(r"(?m)^      if: (.+)$", upload).group(1),
                    "always()",
                )

    def test_working_pushes_are_not_cancelled_before_evidence_finishes(self) -> None:
        self.assertIn("|| github.sha }}", self.build)
        self.assertIn(
            "cancel-in-progress: ${{ github.event_name == 'pull_request' }}",
            self.build,
        )

    def test_workflow_dispatch_reaches_required_gate_without_event_skips(self) -> None:
        document = parse_workflow_yaml(self.build)
        triggers = document.get("on")
        self.assertIsInstance(triggers, dict)
        assert isinstance(triggers, dict)
        self.assertIn("workflow_dispatch", triggers)

        jobs = document["jobs"]
        gate = jobs.get("required-ci-gate")
        self.assertIsInstance(gate, dict)
        assert isinstance(gate, dict)
        self.assertEqual(gate.get("if"), "always()")
        self.assertEqual(gate.get("needs"), list(REQUIRED_CI_JOBS))

        for job_id in REQUIRED_CI_JOBS:
            with self.subTest(job_id=job_id):
                job = jobs.get(job_id)
                self.assertIsInstance(job, dict)
                assert isinstance(job, dict)
                if job_id == "aggregate-test-stats":
                    self.assertEqual(job.get("if"), "always()")
                else:
                    self.assertNotIn("if", job)
                self.assertNotIn("continue-on-error", job)

        concurrency = document.get("concurrency")
        self.assertIsInstance(concurrency, dict)
        assert isinstance(concurrency, dict)
        self.assertEqual(concurrency.get("cancel-in-progress"), "${{ github.event_name == 'pull_request' }}")

    def test_manual_required_failure_probe_is_explicit_and_default_off(self) -> None:
        document = parse_workflow_yaml(self.build)
        triggers = document.get("on")
        self.assertIsInstance(triggers, dict)
        assert isinstance(triggers, dict)
        dispatch = triggers.get("workflow_dispatch")
        self.assertIsInstance(dispatch, dict)
        assert isinstance(dispatch, dict)

        inputs = dispatch.get("inputs")
        self.assertIsInstance(inputs, dict)
        assert isinstance(inputs, dict)
        probe = inputs.get("simulate_required_job_failure")
        self.assertIsInstance(probe, dict)
        assert isinstance(probe, dict)
        self.assertEqual(probe.get("type"), "boolean")
        self.assertEqual(probe.get("default"), False)
        self.assertEqual(probe.get("required"), False)

        jobs = document["jobs"]
        tooling = jobs.get("validate-ci-tools")
        self.assertIsInstance(tooling, dict)
        assert isinstance(tooling, dict)
        steps = tooling.get("steps")
        self.assertIsInstance(steps, list)
        assert isinstance(steps, list)
        step = next(
            (candidate for candidate in steps if candidate.get("name") == "Controlled required-job failure probe"),
            None,
        )
        self.assertIsNotNone(step)
        assert isinstance(step, dict)
        self.assertEqual(
            step.get("if"),
            "github.event_name == 'workflow_dispatch' && inputs.simulate_required_job_failure == true",
        )
        self.assertIn("exit 1", step.get("run", ""))
        self.assertNotIn("continue-on-error", tooling)

    def test_generated_documentation_runs_for_direct_pushes(self) -> None:
        block = named_step(self.build, "Verify all generated documentation and statistics")
        self.assertNotRegex(block, r"(?m)^\s+if:")

    def test_generated_metrics_publish_only_to_the_moving_state_tag(self) -> None:
        self.assertIn("STATE_REF: refs/tags/generated-repository-metrics", self.loc_counter)
        self.assertIn('"HEAD:${STATE_REF}"', self.loc_counter)
        self.assertIn("--force-with-lease=\"${STATE_REF}:${EXPECTED_REMOTE_OBJECT}\"", self.loc_counter)
        self.assertNotIn('"HEAD:refs/heads/Working"', self.loc_counter)
        self.assertNotIn("gh workflow run", self.loc_counter)
        self.assertIn("repository-metrics-source.json", self.loc_counter)

    def test_generated_metrics_have_a_dedicated_publication_queue(self) -> None:
        self.assertIn("  group: sparkengine-repository-metrics-publication", self.loc_counter)
        self.assertIn("  cancel-in-progress: false", self.loc_counter)
        self.assertNotIn("  group: sparkengine-publication-global", self.loc_counter)

    def test_readme_ci_badge_tracks_fail_closed_aggregate_workflow(self) -> None:
        self.assertIn("[![Trusted exact-source CI]", self.readme)
        self.assertIn(
            "https://github.com/Krilliac/SparkEngine/actions/workflows/"
            "trusted-ci-aggregate.yml/badge.svg?branch=Working",
            self.readme,
        )
        self.assertIn(
            "https://github.com/Krilliac/SparkEngine/actions/workflows/"
            "trusted-ci-aggregate.yml?query=branch%3AWorking",
            self.readme,
        )
        self.assertNotIn("[![Current commit checks]", self.readme)
        self.assertNotIn("github/check-runs", self.readme)
        self.assertNotIn("github/checks-status", self.readme)
        self.assertNotIn("github/check-suites", self.readme)

    def test_trusted_aggregate_commit_status_live_response_shapes(self) -> None:
        result = subprocess.run(
            ["node", ".github/scripts/test-trusted-ci-aggregate-status.js"],
            cwd=REPO_ROOT,
            check=False,
            capture_output=True,
            text=True,
        )
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_trusted_ci_badge_workflow_is_exact_and_fail_closed(self) -> None:
        aggregate = TRUSTED_CI_AGGREGATE_WORKFLOW.read_text(encoding="utf-8")
        self.assertEqual(aggregate.count("statusContract.loadBoundedCheckRuns"), 2)
        self.assertEqual(
            aggregate.count("listPage: ({ page, per_page }) => github.rest.checks.listForRef"),
            2,
            "Both badge inventories must use complete bounded check pagination.",
        )
        self.assertEqual(
            aggregate.count("statusContract.loadBoundedCommitStatusHistory"),
            7,
            "Every aggregate status-history read must use the bounded authenticated loader.",
        )
        self.assertEqual(
            aggregate.count(
                "listPage: ({ page, per_page }) => github.rest.repos.listCommitStatusesForRef"
            ),
            7,
            "Every bounded history loader must bind its own GitHub status endpoint.",
        )
        self.assertIn(
            "statuses.length > statusContract.COMMIT_STATUS_HISTORY_MAX_RECORDS",
            aggregate,
        )
        header = aggregate[: aggregate.index("jobs:")]
        self.assertIn('name: "Trusted Exact-Source CI"', aggregate)
        self.assertIn("push:\n    branches: [Working]", header)
        self.assertIn(
            'workflows: ["Build Matrix Verifier", "CodeQL Trusted Reporter"]',
            header,
        )
        self.assertIn("types: [in_progress, completed]", header)
        self.assertNotIn("workflow_dispatch:", header)
        self.assertIn("schedule:", header)
        self.assertNotIn("group: trusted-ci-aggregate", header)
        exact_job = yaml_section(aggregate, "exact-source", indent=2)
        job_concurrency = yaml_section(exact_job, "concurrency", indent=4)
        self.assertTrue(exact_field(job_concurrency, "group", "trusted-ci-aggregate", indent=6))
        self.assertTrue(exact_field(job_concurrency, "cancel-in-progress", "false", indent=6))
        self.assertEqual(aggregate.count("group: trusted-ci-aggregate"), 1)
        self.assertEqual(aggregate.count("actions: read"), 1)
        self.assertEqual(aggregate.count("contents: read"), 1)
        self.assertEqual(aggregate.count("statuses: write"), 1)
        self.assertEqual(aggregate.count("checks: write"), 1)
        self.assertNotRegex(aggregate, r"(?m)^\s+(?:actions|contents): write\s*$")
        self.assertIn("ref: Working", aggregate)
        self.assertIn("persist-credentials: false", aggregate)
        self.assertIn("github.workflow_sha", aggregate)
        self.assertIn("refs/heads/Working", aggregate)
        self.assertIn("verify-exact-required-gate.py", aggregate)
        self.assertIn("TARGET_SHA", aggregate)
        self.assertIn("GH_TOKEN", aggregate)
        self.assertIn("Upload exact trusted-CI receipt", aggregate)
        self.assertIn("Create pending exact-source badge check", aggregate)
        self.assertIn("Finalize exact-source badge check", aggregate)
        self.assertIn("Trusted Exact-Source CI Aggregate", aggregate)
        self.assertIn("Mark exact aggregate status pending", aggregate)
        self.assertIn("Reap abandoned exact-source badge checks", aggregate)
        self.assertIn("Detect terminal-ready exact evidence", aggregate)
        self.assertIn("Recheck terminal-ready exact evidence", aggregate)
        self.assertIn("Neutralize superseded exact-source badge check", aggregate)
        self.assertIn("Finalize exact aggregate status", aggregate)
        self.assertIn("Trusted Exact-Source CI / Aggregate", aggregate)
        self.assertIn("trusted-ci-aggregate-status.js", aggregate)
        self.assertIn("hasCurrentPendingLease", aggregate)
        self.assertIn("getCombinedStatusForRef", aggregate)
        self.assertIn("listCommitStatusesForRef", aggregate)
        self.assertNotIn("status.sha", aggregate)
        terminal_ready = "steps.terminal-readiness.outputs.ready == 'true'"
        readiness = named_step(aggregate, "Detect terminal-ready exact evidence")
        self.assertIn("hasTerminalReporterSet", readiness)
        self.assertIn("isExactCompletedReporterEvent", readiness)
        self.assertIn("getCombinedStatusForRef", readiness)
        self.assertIn("listCommitStatusesForRef", readiness)
        self.assertIn("getWorkflowRun", readiness)
        self.assertIn("context.eventName === 'schedule'", readiness)
        self.assertIn("context.payload.workflow_run", readiness)
        self.assertIn("context.payload.action", readiness)
        recheck = named_step(aggregate, "Recheck terminal-ready exact evidence")
        self.assertIn("hasTerminalReporterSet", recheck)
        self.assertIn("getCombinedStatusForRef", recheck)
        self.assertIn("listCommitStatusesForRef", recheck)
        self.assertIn("isExactCompletedReporterEvent", recheck)
        self.assertIn("getWorkflowRun", recheck)
        reaper = named_step(aggregate, "Reap abandoned exact-source badge checks")
        self.assertIn(
            "if: always() && steps.trusted-attestation.outcome == 'success'",
            reaper,
        )
        self.assertIn("check.status === 'in_progress'", reaper)
        self.assertIn("isCompletedSuccess", reaper)
        self.assertIn("run.conclusion === 'success'", reaper)
        self.assertIn("getWorkflowRunAttempt", reaper)
        self.assertIn("attempt_number: runAttempt", reaper)
        self.assertIn("conclusion: 'neutral'", reaper)
        neutralizer = named_step(aggregate, "Neutralize superseded exact-source badge check")
        self.assertIn("conclusion: 'neutral'", neutralizer)
        badge_create = named_step(aggregate, "Create pending exact-source badge check")
        self.assertIn(f"if: {terminal_ready}", badge_create)
        exact_gate = named_step(aggregate, "Verify both trusted exact-source evidence chains")
        self.assertIn(f"if: {terminal_ready}", exact_gate)
        finalize_badge = named_step(aggregate, "Finalize exact-source badge check")
        self.assertIn(
            "steps.terminal-publication-readiness.outputs.ready == 'true'",
            finalize_badge,
        )
        badge_reporter_race = finalize_badge[
            finalize_badge.index("if (!liveTerminal)") : finalize_badge.index("const outcomes")
        ]
        self.assertIn("core.setFailed", badge_reporter_race)
        self.assertIn(
            "current.status === 'completed' && current.conclusion === 'neutral'",
            finalize_badge,
        )
        self.assertNotIn("if (current.status === 'completed') return", finalize_badge)
        finalize_status = named_step(aggregate, "Finalize exact aggregate status")
        self.assertIn(
            "if: always() && steps.aggregate-status.outputs.status-id != '' && "
            + "steps.terminal-publication-readiness.outputs.ready == 'true'",
            finalize_status,
        )
        self.assertIn("conclusion: 'neutral'", aggregate)
        self.assertIn("exactSuccess && workingIsExact ? 'success' : 'failure'", aggregate)
        self.assertIn("conclusion,", aggregate)
        self.assertIn("if (!ownsPendingLease)", finalize_status)
        self.assertIn("if (state !== 'success')", finalize_status)
        self.assertEqual(aggregate_failure_terminalization_errors(aggregate), [])
        reporter_race = finalize_status[
            finalize_status.index("if (!liveTerminal)") : finalize_status.index("if (!ownsPendingLease)")
        ]
        self.assertIn("core.setFailed", reporter_race)
        superseded_race = finalize_status[
            finalize_status.index("if (!ownsPendingLease)") : finalize_status.index("if (state !== 'success')")
        ]
        self.assertIn("core.setFailed", superseded_race)
        self.assertIn("state: 'success'", finalize_status)
        self.assertIn("pendingDescription", finalize_status)
        pending_badge = named_step(
            aggregate, "Keep workflow badge fail-closed until exact evidence is terminal"
        )
        self.assertIn(
            "if: always() && steps.terminal-publication-readiness.outputs.ready != 'true'",
            pending_badge,
        )
        self.assertIn("exit 1", pending_badge)
        self.assertIn("neutralizePublishedCheck", finalize_status)
        self.assertIn("CHECK_ID", finalize_status)
        self.assertIn(
            "current.status === 'completed' && current.conclusion === 'neutral'",
            finalize_status,
        )
        self.assertIn("catch (error)", finalize_status)
        self.assertIn("Aggregate evaluation or publication was uncertain", finalize_status)
        self.assertIn("aggregateSuccessPublished = true", finalize_status)
        self.assertIn("Post-publication reporter identity changed", finalize_status)
        self.assertIn("Post-publication aggregate success identity changed", finalize_status)
        self.assertIn("publishedAggregate.id", finalize_status)
        self.assertIn("aggregate was superseded after publication", finalize_status)
        self.assertIn("state: 'failure'", finalize_status)
        self.assertIn("per_page: 100", aggregate)
        self.assertIn("prior.status === 'completed'", aggregate)
        self.assertIn("['success', 'neutral'].includes(prior.conclusion)", aggregate)
        self.assertIn("action: context.payload.action", readiness)
        self.assertIn("app?.slug !== 'github-actions'", aggregate)
        self.assertIn("details_url", aggregate)
        self.assertIn("/runs/${check?.id}", aggregate)
        self.assertIn("String(check.details_url || '') !== `${detailsPrefix}${check.id}`", aggregate)
        self.assertNotIn("details_url: detailsUrl", aggregate)
        self.assertIn("trusted-ci-final-gate.env", aggregate)
        self.assertIn("listCommitStatusesForRef", aggregate)
        self.assertIn("build_matrix_status_id", aggregate)
        self.assertIn("codeql_status_id", aggregate)
        self.assertIn("currentBadge.status !== 'in_progress'", aggregate)
        self.assertIn("currentBadge.conclusion !== null", aggregate)
        self.assertNotIn("continue-on-error", aggregate)
        self.assertNotIn("|| true", aggregate)

    def test_trusted_aggregate_failure_terminalization_rejects_hostile_mutations(self) -> None:
        aggregate = TRUSTED_CI_AGGREGATE_WORKFLOW.read_text(encoding="utf-8")
        self.assertEqual(aggregate_failure_terminalization_errors(aggregate), [])
        mutations = {
            "pending identity validation removed": aggregate.replace(
                "statusContract.validateLatestPendingStatus({",
                "statusContract.hasCurrentPendingLease({",
                1,
            ),
            "failure changed to pending": aggregate.replace(
                "state: 'failure'", "state: 'pending'", 1
            ),
            "published identity detached": aggregate.replace(
                "postFailureMatches[0].id !== publishedFailure.id",
                "postFailureMatches[0].id < 1",
                1,
            ),
            "bot identity weakened": aggregate.replace(
                "postFailureListed.creator?.id !== 41898282",
                "!postFailureListed.creator",
                1,
            ),
            "post-verification rejection removed": aggregate.replace(
                "throw new Error('Post-publication aggregate failure identity changed.');",
                "core.notice('Aggregate failure identity changed.');",
                1,
            ),
            "action fails before publish": aggregate.replace(
                "const publishedFailure = await statusContract.publishValidatedTerminalStatus({",
                "core.setFailed(`Trusted exact-source aggregate status failed: ${outcomes.join(', ')}; Working exact: ${workingIsExact}.`);\n"
                "            const publishedFailure = await statusContract.publishValidatedTerminalStatus({",
                1,
            ),
        }
        for label, mutated in mutations.items():
            with self.subTest(mutation=label):
                self.assertNotEqual(mutated, aggregate, "mutation fixture did not alter YAML")
                self.assertTrue(aggregate_failure_terminalization_errors(mutated), label)

    def test_site_data_publishes_exact_success_or_api_bound_failure_to_configured_ref(self) -> None:
        self.assertEqual(self.site_data_publish.count("--staged-build-only"), 1)
        self.assertEqual(
            self.site_data_publish.count("verify-exact-required-gate.py"), 4
        )
        self.assertIn("Wait for trusted exact-commit CI evidence", self.site_data_publish)
        self.assertIn("SOURCE_RUN_ATTEMPT", self.site_data_publish)
        self.assertEqual(
            self.site_data_publish.count("STATE_REF: ${{ vars.SITE_DATA_PUBLIC_REF || 'refs/tags/site-data' }}"),
            2,
        )
        self.assertIn("refs/tags/site-data|refs/heads/site-data", self.site_data_publish)
        self.assertIn("publication_status.py write", self.site_data_publish)
        self.assertIn("--run-file \"$RUNNER_TEMP/build-evidence-run.json\"", self.site_data_publish)
        self.assertIn("Refuse a superseded Build run on the same commit", self.site_data_publish)
        self.assertIn("steps.latest-run.outputs.latest", self.site_data_publish)
        self.assertIn('"HEAD:${STATE_REF}"', self.site_data_publish)
        self.assertIn(
            '--force-with-lease="${STATE_REF}:${EXPECTED_SITE_OBJECT}"',
            self.site_data_publish,
        )
        self.assertNotIn("HEAD:site-data", self.site_data_publish)
        self.assertNotIn("switch --create site-data", self.site_data_publish)
        self.assertEqual(
            self.site_data_publish.count("      statuses: read"),
            2,
            "both site-data jobs that invoke the exact gate need status read permission",
        )
        self.assertIn("id: exact-gate", self.site_data_publish)
        self.assertEqual(
            self.site_data_publish.count("exact_evidence.py write"), 1
        )
        self.assertEqual(
            self.site_data_publish.count("--exact-evidence-file"), 2
        )
        self.assertEqual(
            self.site_data_publish.count("--require-exact-evidence"), 3
        )
        self.assertIn("EXACT_BUILD_MATRIX_STATUS_ID: ${{ steps.exact-gate.outputs.build_matrix_status_id }}", self.site_data_publish)
        self.assertIn("EXACT_CODEQL_STATUS_ID: ${{ steps.exact-gate.outputs.codeql_status_id }}", self.site_data_publish)
        publish_step = named_step(
            self.site_data_publish,
            "Recheck exact staged evidence, commit, and publish the site-data tag",
        )
        final_gate = publish_step.rindex("verify-exact-required-gate.py")
        exact_compare = publish_step.index("verify-gate-output", final_gate)
        state_compare = publish_step.index("REMOTE_OBJECT_NOW=", exact_compare)
        tag_push = publish_step.index('"HEAD:${STATE_REF}"', state_compare)
        self.assertLess(final_gate, exact_compare)
        self.assertLess(exact_compare, state_compare)
        self.assertLess(state_compare, tag_push)
        self.assertIn('if test "$EVIDENCE_CONCLUSION" = success; then', publish_step)
        self.assertIn('if test "$EVIDENCE_CONCLUSION" != success; then', publish_step)
        self.assertIn('diff --recursive --brief --exclude=.git --exclude=status.json', publish_step)
        self.assertIn('test -f "$PAYLOAD_DIR/status.json"', publish_step)
        self.assertIn('run["conclusion"] == conclusion', publish_step)
        self.assertIn('newest["id"] == run["id"]', publish_step)
        self.assertNotIn("continue-on-error", publish_step)
        self.assertNotIn("|| true", publish_step)

        proof = named_step(self.site_data_publish, "Repeat the complete repository proof")
        first_site_generation = proof.index("python3 tools/site-data/generate.py")
        docs_validation = proof.index("python3 tools/site-data/validate.py --docs")
        self.assertGreater(
            docs_validation,
            first_site_generation,
            "clean-checkout docs validation must follow API generation",
        )

    def test_release_controller_cannot_run_from_a_caller_selected_ref(self) -> None:
        header = self.release[: self.release.index("permissions:")]
        self.assertIn("repository_dispatch:", header)
        self.assertNotIn("workflow_dispatch:", header)
        self.assertNotIn("  push:", header)
        controller = named_step(self.release, "Attest current trusted release controller")
        self.assertIn('EVENT_REF" != "refs/heads/Working', controller)
        self.assertIn('LOCAL_SHA" != "$WORKFLOW_SHA', controller)
        self.assertIn('LOCAL_SHA" != "$REMOTE_SHA', controller)

    def test_release_sbom_output_matches_every_consumer(self) -> None:
        self.assertEqual(release_sbom_name_errors(self.release), [])
        consumer = (REPO_ROOT / ".github" / "scripts" / "verify_published_stable_release.py").read_text(encoding="utf-8")
        self.assertIn(f'"{CANONICAL_RELEASE_SBOM}"', consumer)

    def test_release_sbom_name_contract_rejects_drift(self) -> None:
        output_line = f"        output-file: {CANONICAL_RELEASE_SBOM}\n"
        bundle_argument = f'--sbom "$GITHUB_WORKSPACE/{CANONICAL_RELEASE_SBOM}"'
        self.assertIn(output_line, self.release)
        self.assertIn(bundle_argument, self.release)
        mutations = {
            "action writes another name": self.release.replace(
                output_line, "        output-file: SparkEngine.spdx.json\n", 1),
            "bundle verifier reads another name": self.release.replace(
                bundle_argument, '--sbom "$GITHUB_WORKSPACE/SparkEngine.spdx.json"', 1),
        }
        if f"        sbom: {CANONICAL_RELEASE_SBOM}\n" in self.release:
            mutations["scanner reads another name"] = self.release.replace(
                f"        sbom: {CANONICAL_RELEASE_SBOM}\n", "        sbom: SparkEngine.spdx.json\n", 1)
        for label, mutated in mutations.items():
            with self.subTest(mutation=label):
                self.assertNotEqual(mutated, self.release, label)
                self.assertTrue(release_sbom_name_errors(mutated), label)

    def test_release_prepare_runs_supply_chain_policy_before_metadata(self) -> None:
        policy = named_step(self.release, "Supply-chain policy check")
        metadata = named_step(self.release, "Compute release metadata")
        self.assertIn("python3 tools/check-supply-chain.py --ci", policy)
        self.assertNotIn("continue-on-error", policy)
        self.assertNotIn("|| true", policy)
        self.assertLess(self.release.index(policy), self.release.index(metadata))

    def test_release_metadata_requires_one_source_version_and_changelog_entry(self) -> None:
        block = named_step(self.release, "Compute release metadata")
        step_script = textwrap.dedent(block.split("run: |\n", 1)[1])
        declaration = 'set(SPARK_ENGINE_VERSION "1.2.3" CACHE STRING "Engine version")\n'
        heading = "## [1.2.3] - 2026-09-07\n\n### Fixed\n- Fixture release note.\n"
        cases = (
            ("matching", "v1.2.3", declaration, heading, 0),
            ("heading without date", "v1.2.3", declaration, "## [1.2.3]\n", 0),
            ("version mismatch", "v9.8.7", declaration, "## [9.8.7]\n", 1),
            ("duplicate default", "v1.2.3", declaration * 2, heading, 1),
            ("conflicting default", "v1.2.3", declaration + declaration.replace("1.2.3", "9.8.7"), heading, 1),
            ("multiline duplicate", "v1.2.3", declaration + 'set(\n SPARK_ENGINE_VERSION "9.8.7")\n', heading, 1),
            ("indented duplicate", "v1.2.3", declaration + "  " + declaration, heading, 1),
            ("missing default", "v1.2.3", "", heading, 1),
            ("unreleased only", "v1.2.3", declaration, "## [Unreleased]\n", 1),
            ("missing changelog", "v1.2.3", declaration, None, 1),
            ("duplicate heading", "v1.2.3", declaration, heading * 2, 1),
            ("other release", "v1.2.3", declaration, "## [1.2.30]\n", 1),
            ("nonheading mention", "v1.2.3", declaration, "See [1.2.3] for details.\n", 1),
            ("regex lookalike", "v1.2.3", declaration, "## [1x2x3]\n", 1),
            ("malformed tag", "v1.2.3-rc1", declaration, heading, 1),
        )
        for label, tag, cmake, changelog, status in cases:
            with self.subTest(label=label), tempfile.TemporaryDirectory() as raw:
                root = Path(raw)
                script = local_release_fixture_script(step_script, root)
                (root / "CMakeLists.txt").write_text(cmake, encoding="utf-8")
                if changelog is not None:
                    (root / "CHANGELOG.md").write_text(changelog, encoding="utf-8")
                output = root / "outputs"
                completed = subprocess.run(
                    [bash_executable(), "-c", script], cwd=root, text=True, capture_output=True,
                    env={**os.environ, "EVENT_NAME": "repository_dispatch", "INPUT_RELEASE_TAG": tag,
                         "GITHUB_OUTPUT": str(output)},
                )
                self.assertEqual(completed.returncode, status, completed.stderr)
                values = dict(line.split("=", 1) for line in output.read_text().splitlines()) if output.exists() else {}
                if status:
                    self.assertNotIn("is_versioned", values, "Rejected metadata must not emit release outputs")
                else:
                    self.assertEqual(values, {"tag": tag, "version": "1.2.3", "cmake_version": "1.2.3",
                                              "is_versioned": "true"})

    def test_nightly_metadata_does_not_require_versioned_changelog(self) -> None:
        block = named_step(self.release, "Compute release metadata")
        step_script = textwrap.dedent(block.split("run: |\n", 1)[1])
        for event, tag in (("schedule", ""), ("schedule", "v9.8.7"), ("repository_dispatch", "")):
            with self.subTest(event=event, tag=tag), tempfile.TemporaryDirectory() as raw:
                root = Path(raw)
                script = local_release_fixture_script(step_script, root)
                (root / "CMakeLists.txt").write_text(
                    'set(SPARK_ENGINE_VERSION "1.2.3" CACHE STRING "Engine version")\n', encoding="utf-8")
                output = root / "outputs"
                completed = subprocess.run(
                    [bash_executable(), "-c", script], cwd=root, text=True, capture_output=True,
                    env={**os.environ, "EVENT_NAME": event, "INPUT_RELEASE_TAG": tag,
                         "GITHUB_OUTPUT": str(output), "GITHUB_RUN_ID": "123",
                         "GITHUB_RUN_ATTEMPT": "1", "GITHUB_SHA": "a" * 40},
                )
                self.assertEqual(completed.returncode, 0, completed.stderr)
                self.assertEqual(dict(line.split("=", 1) for line in output.read_text().splitlines()),
                                 {"tag": "nightly-123-1-aaaaaaaaaaaa", "version": "nightly", "cmake_version": "1.2.3",
                                  "is_versioned": "false"})

    def test_nightly_metadata_rejects_untrusted_run_identity(self) -> None:
        block = named_step(self.release, "Compute release metadata")
        step_script = textwrap.dedent(block.split("run: |\n", 1)[1])
        for run_id, attempt, sha in (("", "1", "a" * 40), ("0", "1", "a" * 40), ("123", "", "a" * 40),
                                     ("123", "1", "a" * 39), ("123", "1", "not-a-sha")):
            with self.subTest(run_id=run_id, attempt=attempt, sha=sha), tempfile.TemporaryDirectory() as raw:
                root = Path(raw)
                script = local_release_fixture_script(step_script, root)
                (root / "CMakeLists.txt").write_text(
                    'set(SPARK_ENGINE_VERSION "1.2.3" CACHE STRING "Engine version")\n', encoding="utf-8")
                output = root / "outputs"
                completed = subprocess.run(
                    [bash_executable(), "-c", script], cwd=root, text=True, capture_output=True,
                    env={**os.environ, "EVENT_NAME": "schedule", "INPUT_RELEASE_TAG": "",
                         "GITHUB_OUTPUT": str(output), "GITHUB_RUN_ID": run_id,
                         "GITHUB_RUN_ATTEMPT": attempt, "GITHUB_SHA": sha},
                )
                self.assertNotEqual(completed.returncode, 0)
                self.assertIn("nightly tag generation failed", completed.stderr)
                self.assertFalse(output.exists() and output.read_text(), "Rejected nightly must not emit outputs")

    def test_release_concurrency_uses_only_supported_github_schema(self) -> None:
        release_job = self.release[self.release.index("  release:\n") :]
        concurrency = release_job[
            release_job.index("    concurrency:\n") : release_job.index("\n    steps:\n")
        ]
        self.assertIn("      group: sparkengine-publication-global", concurrency)
        self.assertIn("      cancel-in-progress: false", concurrency)
        self.assertNotIn("queue:", concurrency)

    def test_all_workflow_concurrency_uses_supported_github_schema(self) -> None:
        offenders = []
        for path in sorted((REPO_ROOT / ".github" / "workflows").glob("*.yml")):
            if re.search(r"(?m)^\s+queue:\s*", path.read_text(encoding="utf-8")):
                offenders.append(path.name)
        self.assertEqual(offenders, [])

    def test_windows_package_native_failures_stop_the_step(self) -> None:
        windows = yaml_section(self.release, "build-windows", indent=2)
        for name in ("Validate external package consumption", "Extract and smoke-test portable package",
                     "Validate Windows stable runtime component layout"):
            block = named_step(windows, name)
            # The step-level env: mapping follows the run body, so cut the body at the
            # next 6-space step key before dedenting.
            body = re.split(r"(?m)^      [A-Za-z_-]+:", block.split("run: |\n", 1)[1], maxsplit=1)[0]
            lines = textwrap.dedent(body).splitlines()
            native_ends = []
            in_native = False
            for index, line in enumerate(lines):
                if re.match(r"^(cmake|ctest|python)\s", line):
                    in_native = True
                if in_native and not line.rstrip().endswith("`"):
                    native_ends.append(index)
                    in_native = False
            self.assertGreaterEqual(len(native_ends), 4, name)
            for end in native_ends:
                with self.subTest(step=name, command=lines[end]):
                    self.assertLess(end + 1, len(lines), "Native status must be checked immediately")
                    self.assertRegex(lines[end + 1], r"^if \(\$LASTEXITCODE -ne 0\) \{ exit \$LASTEXITCODE \}$")

    def test_release_package_gates_reject_advisory_conditional_or_shell_bypasses(self) -> None:
        mutations = {
            "advisory Linux package job": self.release.replace(
                "  build-linux:\n    needs: [prepare]\n",
                "  build-linux:\n    needs: [prepare]\n    continue-on-error: true\n",
                1,
            ),
            "conditional Linux package smoke": self.release.replace(
                "    - name: Extract and smoke-test portable package\n      run: |\n",
                "    - name: Extract and smoke-test portable package\n      if: always()\n      run: |\n",
                1,
            ),
            "Linux shell error suppression": self.release.replace(
                "    - name: Extract and smoke-test portable package\n      run: |\n        archive_count=",
                "    - name: Extract and smoke-test portable package\n      run: |\n        set +e\n        archive_count=",
                1,
            ),
            "custom Linux shell suppresses failure": self.release.replace(
                "    - name: Extract and smoke-test portable package\n      run: |\n",
                "    - name: Extract and smoke-test portable package\n      shell: bash {0} || true\n      run: |\n",
                1,
            ),
            "Windows package shell suppresses failure": self.release.replace(
                "    - name: Extract and smoke-test portable package\n      shell: pwsh\n",
                "    - name: Extract and smoke-test portable package\n      shell: pwsh -Command {0} || exit 0\n",
                1,
            ),
        }

        self.assertEqual(release_package_gate_errors(self.release), [])
        for label, mutated in mutations.items():
            with self.subTest(mutation=label):
                self.assertNotEqual(mutated, self.release)
                self.assertTrue(release_package_gate_errors(mutated), label)

    def test_native_msi_qualification_blocks_package_upload_and_retains_logs(self) -> None:
        windows = yaml_section(self.release, "build-windows", indent=2)
        block = named_step(windows, "Qualify Windows stable MSI install upgrade rollback repair and uninstall")
        self.assertIn("if: needs.prepare.outputs.is_versioned == 'true'", block)
        self.assertIn("python .github/scripts/qualify-windows-msi.py", block)
        self.assertIn("python .github/scripts/write-shipping-package-manifest.py", block)
        self.assertIn("python .github/scripts/provision-previous-windows-msi.py", block)
        self.assertIn('--repository "${{ github.repository }}"', block)
        # Step outputs and matrix values reach the script through env, never by
        # template expansion into the pwsh source (zizmor template-injection).
        self.assertIn("SPARK_CMAKE_VERSION: ${{ needs.prepare.outputs.cmake_version }}", block)
        self.assertIn("SPARK_BUILD_DIR: ${{ matrix.build_dir }}", block)
        run = block[block.index("      run: |"):]
        self.assertNotIn("${{ needs.", run)
        self.assertNotIn("${{ matrix.", run)
        self.assertNotIn("${{ vars.", run)
        self.assertIn('--current-version "$env:SPARK_CMAKE_VERSION"', block)
        self.assertIn("provisioning-receipt.json", block)
        self.assertNotIn("SPARK_PREVIOUS_WINDOWS_PACKAGE_DIR", block)
        self.assertNotIn("SPARK_PREVIOUS_WINDOWS_PACKAGE_MANIFEST", block)
        self.assertIn('--manifest "${{ github.workspace }}/$env:SPARK_BUILD_DIR/SparkEngineGameModules.cmake"', block)
        self.assertIn('$packageManifest = "${{ github.workspace }}/$env:SPARK_BUILD_DIR/packages/shipping-package-manifest.json"', block)
        self.assertIn("--package-manifest $packageManifest", block)
        self.assertIn("--previous-packages $previousPackages", block)
        self.assertIn("--previous-version $previousVersion", block)
        self.assertIn("--previous-package-manifest $previousManifest", block)
        self.assertIn("--previous-receipt $previousReceipt", block)
        self.assertIn('--runner-temp "${{ runner.temp }}"', block)
        self.assertIn('--source-sha "${{ github.sha }}"', block)
        self.assertTrue(block.rstrip().endswith("if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }"))
        self.assertNotIn("continue-on-error", block)
        self.assertLess(windows.index("Generate CPack packages"), windows.index("Qualify Windows stable MSI"))
        self.assertLess(windows.index("Qualify Windows stable MSI"), windows.index("Upload packaged artifact"))
        upload = named_step(windows, "Upload packaged artifact")
        self.assertIn("shipping-package-manifest.json", upload)
        logs = named_step(windows, "Upload native MSI qualification diagnostics")
        self.assertIn("if: always()", logs)
        self.assertIn("path: msi-qualification/\n", logs)
        self.assertIn("test_qualify_windows_msi.py", self.build)

    def test_msi_qualification_aligns_hosted_server_install_policy_first(self) -> None:
        # Windows Server images default DisableMsi to 1, which blocks the non-elevated
        # per-user Shipping MSI (exit 1625). Every qualification must first apply the
        # hosted-only client-default policy script and keep its evidence.
        policy = ('& "${{ github.workspace }}/.github/scripts/set-hosted-msi-client-policy.ps1" '
                  '-Evidence "${{ github.workspace }}/msi-install-policy/install-policy.json"')
        windows = yaml_section(self.release, "build-windows", indent=2)
        smoke = yaml_section(self.build, "module-profile-package-smoke", indent=2)
        blocks = [
            named_step(windows, "Qualify Windows v0.9.0 predecessor MSI bootstrap install repair and uninstall"),
            named_step(windows, "Qualify Windows stable MSI install upgrade rollback repair and uninstall"),
            named_step(smoke, "Qualify installed SparkGameFPS package"),
        ]
        for block in blocks:
            self.assertEqual(block.count(policy), 1, block)
            self.assertLess(block.index(policy), block.index("python .github/scripts/qualify-windows-msi.py"))
        # The policy evidence has its own artifact. Adding it to an existing upload would move that
        # artifact's root above msi-qualification/ (least common ancestor), and module-evidence
        # reads package-smoke.log from the root of the package smoke evidence artifact.
        evidence = named_step(smoke, "Upload package smoke evidence")
        evidence_paths = [line.strip() for line in evidence.splitlines()
                          if line.strip().startswith("msi-") and line.strip().endswith((".log", ".json"))]
        self.assertIn("msi-qualification/package-smoke.log", evidence_paths)
        self.assertTrue(all(path.startswith("msi-qualification/") for path in evidence_paths), evidence_paths)
        self.assertIn("path: msi-qualification/\n", named_step(smoke, "Upload package smoke diagnostics"))
        for workflow in (smoke, windows):
            upload = named_step(workflow, "Upload MSI install-policy evidence")
            self.assertIn("if: always()", upload)
            self.assertIn("path: msi-install-policy/install-policy.json\n", upload)
        script = (REPO_ROOT / ".github/scripts/set-hosted-msi-client-policy.ps1").read_text(encoding="utf-8")
        # Only GitHub-hosted Server runners are changed; self-hosted and client policy is never touched.
        self.assertIn("$isHosted = $runnerEnvironment -eq 'github-hosted'", script)
        self.assertIn("$isServer = [int]$os.ProductType -ne 1", script)
        self.assertIn("certifiesWindows11 = $false", script)
        self.assertNotIn("AlwaysInstallElevated", script.split("#>", 1)[1])

    def test_shipping_ci_publishes_exact_msi_for_package_smoke_without_rebuilding(self) -> None:
        shipping = yaml_section(self.build, "build-windows-shipping", indent=2)
        block = named_step(shipping, "Package Windows Shipping MSI for package-smoke consumer")
        self.assertIn("cpack --config build/windows-shipping/CPackConfig.cmake -G WIX -C MinSizeRel", block)
        self.assertIn("python .github/scripts/write-shipping-package-manifest.py", block)
        self.assertIn('"build/ci-msi-package"', block)
        self.assertIn('SPARK_ENGINE_VERSION:STRING=', block)
        self.assertIn('--out "$packageRoot/shipping-package-manifest.json"', block)
        self.assertNotIn("qualify-windows-msi.py", block)
        self.assertEqual(block.count("if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }"), 2)
        self.assertNotIn("continue-on-error", block)
        self.assertNotIn("cmake --build", block)
        self.assertNotIn("cmake --preset", block)
        self.assertNotIn("if: ", block)
        self.assertLess(shipping.index("validate_pending_authority.py"), shipping.index("Package Windows Shipping MSI"))
        artifact = named_step(shipping, "Upload exact Windows Shipping MSI for package smoke")
        self.assertIn("shipping-package-${{ github.sha }}", artifact)
        self.assertIn("shipping-package-manifest.json", artifact)
        self.assertIn("SparkEngineGameModules.cmake", artifact)
        self.assertIn("if-no-files-found: error", artifact)
        self.assertIn("msi-cpack.log", block)

    def test_package_smoke_job_consumes_exact_shipping_artifact_and_publishes_evidence(self) -> None:
        smoke = yaml_section(self.build, "module-profile-package-smoke", indent=2)
        self.assertIn("needs: [build-windows-shipping]", smoke)
        self.assertIn("runs-on: windows-2022", smoke)
        self.assertIn("shipping-package-${{ github.sha }}", smoke)
        self.assertIn("qualify-windows-msi.py", smoke)
        self.assertIn("--package-manifest", smoke)
        self.assertIn("module-profile-package-smoke-${{ github.sha }}", smoke)
        self.assertIn("msi-qualification/package-smoke.log", smoke)
        self.assertIn("if-no-files-found: error", smoke)
        self.assertNotIn("continue-on-error", smoke)
        self.assertIn(
            "if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }\n\n"
            "      - name: Upload package smoke evidence",
            smoke,
        )

    def test_required_windows_lane_gates_native_package_evidence_contracts(self) -> None:
        windows = yaml_section(self.build, "build-windows-vs2022", indent=2)
        step = named_step(windows, "Test native Windows package evidence producers")
        self.assertIn("if: matrix.config == 'Release'", step)
        self.assertIn("test_write_shipping_package_manifest.py", step)
        self.assertIn("test_provision_previous_windows_msi.py", step)
        self.assertIn("test_qualify_windows_msi.py", step)
        self.assertNotIn("continue-on-error", step)

    def test_stable_runtime_layout_is_validated_before_packaging(self) -> None:
        windows = yaml_section(self.release, "build-windows", indent=2)
        block = named_step(windows, "Validate Windows stable runtime component layout")
        self.assertIn("if: needs.prepare.outputs.is_versioned == 'true'", block)
        self.assertIn("-DSPARK_PACKAGE_LAYOUT=runtime", block)
        self.assertIn("-DSPARK_PACKAGE_PROFILE=stable-v1", block)
        self.assertIn('-DSPARK_PACKAGE_EXPECTED_MODULE_MANIFEST="${{ github.workspace }}/${{ matrix.build_dir }}/SparkEngineGameModules.cmake"', block)
        for component in ("runtime", "tools", "samples"):
            self.assertIn(f"--component {component}", block)
        self.assertNotIn("--component sdk", block)
        self.assertNotIn("SPARK_PACKAGE_VALIDATE_MODULES_ONLY", block)
        self.assertLess(windows.index("Validate Windows stable runtime component layout"),
                        windows.index("Generate CPack packages"))
        logs = named_step(windows, "Upload runtime layout diagnostics")
        self.assertIn("if: always()", logs)
        self.assertIn("runtime-layout.log", logs)

    def test_stable_shipping_build_keeps_validation_separate(self) -> None:
        windows = yaml_section(self.release, "build-windows", indent=2)
        shipping = named_step(windows, "Configure Windows Shipping package")
        validation = named_step(windows, "Configure Windows stable validation")
        tests = named_step(windows, "Test Windows stable validation")
        for block in (shipping, validation, tests):
            self.assertIn("if: needs.prepare.outputs.is_versioned == 'true'", block)
            self.assertNotIn("continue-on-error", block)
        self.assertIn("cmake --preset windows-shipping", shipping)
        self.assertNotIn("-DBUILD_TESTS", shipping)
        self.assertIn("cmake --preset windows-release", validation)
        self.assertIn("ctest --test-dir build/windows-release -C Release", tests)
        self.assertIn("--no-tests=error", tests)
        package_build = named_step(windows, "Build")
        self.assertIn("cmake --build ${{ matrix.build_dir }} --config ${{ matrix.config }}", package_build)
        download = named_step(self.release, "Download channel build artifacts")
        self.assertIn("needs.prepare.outputs.is_versioned == 'true' && 'SparkEngine-Windows-MinSizeRel-packages'", download)

    def test_release_matrix_selects_shipping_only_for_stable_windows(self) -> None:
        block = named_step(self.release, "Determine build configurations")
        script = textwrap.dedent(block.split("run: |\n", 1)[1])
        bash = bash_executable()
        for stable, requested, status in (
            ("true", "both", 0), ("true", "release", 0), ("true", "debug", 1),
            ("false", "both", 0), ("false", "release", 0), ("false", "debug", 0),
            ("true", "unrecognized", 1),
        ):
            with self.subTest(stable=stable, requested=requested), tempfile.TemporaryDirectory() as raw:
                output = Path(raw) / "outputs"
                completed = subprocess.run(
                    [bash, "-c", script], text=True, capture_output=True,
                    env={**os.environ, "IS_VERSIONED": stable, "REQUESTED_CONFIGS": requested,
                         "EVENT_NAME": "repository_dispatch", "GITHUB_OUTPUT": str(output)},
                )
                self.assertEqual(completed.returncode, status, completed.stderr)
                if status:
                    continue
                values = dict(line.split("=", 1) for line in output.read_text().splitlines())
                self.assertIn("windows_matrix", values, "Windows publication configuration must be explicit")
                windows = json.loads(values["windows_matrix"])
                if stable == "true":
                    self.assertEqual(windows, [{"config": "MinSizeRel", "build_dir": "build/windows-shipping",
                                                "profile": "stable-v1"}])
                else:
                    self.assertEqual([row["config"] for row in windows], ["Debug", "Release"])
                    self.assertTrue(all(row["build_dir"] == "build" and row["profile"] == "default"
                                        for row in windows))
                    self.assertEqual(json.loads(values["configs"]), ["Debug", "Release"])

    def test_stable_collection_excludes_nonshipping_artifacts_and_requires_complete_packages(self) -> None:
        block = named_step(self.release, "Collect release assets")
        script = textwrap.dedent(block.split("run: |\n", 1)[1])
        self.assertNotIn("${{ needs.", script)
        names = (
            "SparkEngine-7.8.9-Windows-AMD64-MinSizeRel.zip",
            "SparkEngine-7.8.9-Windows-AMD64-MinSizeRel-Runtime.exe",
            "SparkEngine-7.8.9-Windows-AMD64-MinSizeRel-Runtime.msi",
            "shipping-package-manifest.json",
        )
        for missing in (None, names[0], names[1], names[2], names[3]):
            with self.subTest(missing=missing), tempfile.TemporaryDirectory() as raw:
                root = Path(raw)
                packages = root / "release-assets/SparkEngine-Windows-MinSizeRel-packages"
                packages.mkdir(parents=True)
                for name in names:
                    if name != missing:
                        (packages / name).write_bytes(b"fixture package")
                extras = root / "release-assets/unrelated"
                extras.mkdir()
                for name in ("SparkInstaller-Windows-x64.exe", "SparkEngine-7.8.9-Linux-x86_64-Release.tar.gz",
                             "SparkEngine-7.8.9-Windows-AMD64-Release.zip"):
                    (extras / name).write_bytes(b"not a Shipping package")
                evidence = {
                    "supply-chain/SparkEngine-Lock-SBOM.spdx.json",
                    "supply-chain/reconciliation/reconcile-Windows-MinSizeRel.json",
                    "build-provenance/build-provenance-Windows-MinSizeRel.json",
                }
                for path in evidence:
                    target = root / path
                    target.parent.mkdir(parents=True, exist_ok=True)
                    target.write_text("{}", encoding="utf-8")
                completed = subprocess.run(
                    [bash_executable(), "-c", script], cwd=root, text=True, capture_output=True,
                    env={**os.environ, "IS_VERSIONED": "true", "RELEASE_VERSION": "7.8.9",
                         "GITHUB_OUTPUT": str(root / "outputs"), "GITHUB_STEP_SUMMARY": str(root / "summary")},
                )
                if missing:
                    self.assertNotEqual(completed.returncode, 0, "Missing stable package must block publication")
                else:
                    self.assertEqual(completed.returncode, 0, completed.stderr)
                    assets = (root / "expected-release-assets.txt").read_text().splitlines()
                    self.assertEqual(set(assets), {*names, "SHA256SUMS", *(Path(p).name for p in evidence)})
                    self.assertEqual(assets.count("shipping-package-manifest.json"), 1)

    def test_release_binaries_bind_and_verify_the_requested_cmake_version(self) -> None:
        installer_cmake = (REPO_ROOT / "SparkInstaller" / "CMakeLists.txt").read_text(encoding="utf-8")
        launcher_cmake = (REPO_ROOT / "SparkLauncher" / "CMakeLists.txt").read_text(encoding="utf-8")
        installer_header = (REPO_ROOT / "SparkInstaller" / "src" / "Installer.h").read_text(encoding="utf-8")
        launcher_main = (REPO_ROOT / "SparkLauncher" / "src" / "main.cpp").read_text(encoding="utf-8")
        launch_step = named_step(self.release, "Launch staged executable")

        self.assertIn('SPARK_INSTALLER_VERSION=\\"${PROJECT_VERSION}\\"', installer_cmake)
        self.assertIn('SPARK_LAUNCHER_VERSION=\\"${PROJECT_VERSION}\\"', launcher_cmake)
        self.assertIn("SPARK_INSTALLER_VERSION", installer_header)
        self.assertNotIn('kInstallerVersion = "1.0.0"', installer_header)
        self.assertIn("SPARK_LAUNCHER_VERSION", launcher_main)
        self.assertNotIn('SparkLauncher 1.0.0', launcher_main)
        self.assertIn('EXPECTED_VERSION: ${{ needs.prepare.outputs.cmake_version }}', launch_step)
        self.assertIn('EXPECTED_PLATFORM: ${{ matrix.platform_name }}', launch_step)

        command_match = re.search(
            r'(?m)^\s+((?=[^\n]*grep)(?=[^\n]*installer-version[.]txt)[^\n]+)$',
            launch_step,
        )
        self.assertIsNotNone(command_match, "staged installer version gate is missing")
        self.assertIn(
            "sed $'s/\\r$//' installer-version.txt |",
            command_match.group(1),
            "staged installer version gate must normalize only a trailing CR before exact comparison",
        )
        command = command_match.group(1).replace("installer-version.txt", "-")
        bash = Path(bash_executable())
        self.assertTrue(bash.is_file(), f"bash is unavailable: {bash}")
        environment = dict(os.environ)
        environment.update(EXPECTED_VERSION="7.8.9", EXPECTED_PLATFORM="Linux")
        for displayed, expected_status in (
            ("SparkInstaller 7.8.9 (Linux)\n", 0),
            ("SparkInstaller 7.8.9 (Linux)\r\n", 0),
            ("SparkInstaller 7x8y9 (Linux)\n", 1),
            ("SparkInstaller 7.8.9 (Windows)\n", 1),
        ):
            with self.subTest(displayed=displayed.rstrip()):
                completed = subprocess.run(
                    [str(bash), "-c", command],
                    input=displayed,
                    text=True,
                    env=environment,
                    check=False,
                    capture_output=True,
                )
                self.assertEqual(completed.returncode, expected_status)

        self.assertIn(
            'SPARK_EXPECTED_VERSION_OUTPUT=SparkInstaller ${PROJECT_VERSION} (${_sparkinstaller_platform})',
            installer_cmake,
        )
        self.assertIn(
            'SPARK_EXPECTED_VERSION_OUTPUT=SparkLauncher ${PROJECT_VERSION}',
            launcher_cmake,
        )
        self.assertIn(
            'add_test(NAME SparkInstallerVersion\n        COMMAND "${CMAKE_COMMAND}"',
            installer_cmake,
        )
        for cmake_file in (installer_cmake, launcher_cmake):
            self.assertIn(
                'if(NOT _spark_version_output STREQUAL "${SPARK_EXPECTED_VERSION_OUTPUT}\\n")',
                cmake_file,
            )

    def test_late_release_failure_redrafts_the_exact_durable_release(self) -> None:
        recovery = named_step(self.release, "Recover incomplete public release")
        self.assertIn("      if: failure()", recovery)
        self.assertIn("recover_release_publication.py", recovery)
        self.assertIn(
            'STATE_FILE="$GITHUB_WORKSPACE/badge-repository/.github/badges/downloads-data.json"',
            recovery,
        )
        self.assertIn('--state-file "$STATE_FILE"', recovery)
        self.assertIn('--run-id "$GITHUB_RUN_ID"', recovery)
        self.assertIn('--run-attempt "$GITHUB_RUN_ATTEMPT"', recovery)
        self.assertIn('--source-sha "$GITHUB_SHA"', recovery)
        self.assertNotIn("--release-id", recovery)
        self.assertNotIn("steps.release-freeze.outputs.target_release_id", recovery)

    def test_failed_or_cancelled_release_has_independent_durable_recovery(self) -> None:
        recovery = RELEASE_RECOVERY_WORKFLOW.read_text(encoding="utf-8")
        self.assertIn("workflow_run:", recovery)
        self.assertIn('workflows: ["Publish Builds"]', recovery)
        self.assertIn("types: [completed]", recovery)
        self.assertIn("github.event.workflow_run.conclusion != 'success'", recovery)
        self.assertIn("contents: write", recovery)
        self.assertIn("ref: Working", recovery)
        self.assertIn("persist-credentials: false", recovery)
        self.assertIn("refs/tags/generated-release-counters", recovery)
        self.assertIn("recover_release_publication.py", recovery)
        self.assertIn('--state-file "$RUNNER_TEMP/downloads-data.json"', recovery)
        self.assertIn('--run-id "$SOURCE_RUN_ID"', recovery)
        self.assertIn('--run-attempt "$SOURCE_RUN_ATTEMPT"', recovery)
        self.assertIn('--source-sha "$SOURCE_SHA"', recovery)


if __name__ == "__main__":
    unittest.main(verbosity=2)
