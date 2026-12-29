#!/usr/bin/env python3
"""
SparkEngine Windows Live Testing via Wine

Tests the MinGW-compiled Windows .exe binaries under Wine with DXVK/Lavapipe.
Exercises the exact same D3D11/D3D12 code paths that MSVC compiles.

Stack: D3D11 C++ → MinGW .exe → Wine → DXVK (D3D11→Vulkan) → Lavapipe (CPU)

Usage:
  # After building with: cmake --preset linux-mingw-release && cmake --build build/linux-mingw-release
  python3 tools/test-windows-wine.py [--build-dir build/linux-mingw-release]
"""

from __future__ import annotations

import subprocess
import time
import sys
import os
import signal
import json
import argparse
import shutil
import re
import tempfile
from pathlib import Path
from dataclasses import dataclass
from typing import Optional

SCRIPT_DIR = Path(__file__).resolve().parent
PROJECT_ROOT = SCRIPT_DIR.parent


# ── Test tracking ────────────────────────────────────────────────────

@dataclass
class TestResult:
    name: str
    passed: bool
    detail: str = ""
    phase: str = ""

results: list[TestResult] = []
HAS_WINE64 = False

def test(name: str, condition: bool, detail: str = "", phase: str = ""):
    status = "PASS" if condition else "FAIL"
    print(f"  [{status}] {name}" + (f" — {detail}" if detail else ""))
    results.append(TestResult(name, condition, detail, phase))


def mark_skipped(name: str, detail: str, phase: str):
    """Record a skipped test as a structured non-crashing failure."""
    test(name, False, f"Skipped: {detail}", phase)


# ── Wine helpers ─────────────────────────────────────────────────────

def detect_dxvk() -> Optional[str]:
    """Find DXVK installation. Returns path or None."""
    for candidate in [
        str(PROJECT_ROOT / "ThirdParty" / "dxvk" / "x64"),
        str(PROJECT_ROOT / "build" / "dxvk" / "x64"),
        "/usr/share/dxvk/x64",
        "/usr/lib/dxvk",
        "/opt/dxvk/x64",
    ]:
        if os.path.isfile(os.path.join(candidate, "d3d11.dll")):
            return candidate
    return None


def setup_dxvk(env: dict) -> bool:
    """Install DXVK into the Wine prefix. Returns True if DXVK is active."""
    dxvk_path = detect_dxvk()
    if not dxvk_path:
        return False

    wineprefix = env.get("WINEPREFIX", "")
    sys32 = os.path.join(wineprefix, "drive_c", "windows", "system32")
    if not os.path.isdir(sys32):
        return False

    import shutil
    for dll in ["d3d11.dll", "dxgi.dll"]:
        src = os.path.join(dxvk_path, dll)
        if os.path.isfile(src):
            shutil.copy2(src, os.path.join(sys32, dll))

    # Set DLL overrides
    subprocess.run(
        ["wine64", "reg", "add", r"HKCU\Software\Wine\DllOverrides",
         "/v", "d3d11", "/t", "REG_SZ", "/d", "native", "/f"],
        env=env, capture_output=True, timeout=10
    )
    subprocess.run(
        ["wine64", "reg", "add", r"HKCU\Software\Wine\DllOverrides",
         "/v", "dxgi", "/t", "REG_SZ", "/d", "native", "/f"],
        env=env, capture_output=True, timeout=10
    )
    return True


def get_wine_env() -> dict:
    """Build the Wine environment for software rendering."""
    env = os.environ.copy()
    env["WINEPREFIX"] = str(PROJECT_ROOT / "build" / ".wineprefix")
    # Note: WINEDEBUG=-all can corrupt Wine's exit code on some versions.
    # Use fixme-all to suppress most noise while preserving correct exit codes.
    env["WINEDEBUG"] = "fixme-all"
    # Disable Wine's crash debugger (winedbg) which blocks on crashes
    env["WINEDLLOVERRIDES"] = "winedbg="

    # DXVK state cache: persist compiled Vulkan pipelines across runs
    cache_dir = str(PROJECT_ROOT / "build" / ".dxvk-cache")
    os.makedirs(cache_dir, exist_ok=True)
    env["DXVK_STATE_CACHE_PATH"] = cache_dir
    env["DXVK_STATE_CACHE"] = "1"
    env["LIBGL_ALWAYS_SOFTWARE"] = "1"

    # Find Lavapipe ICD
    for icd in [
        "/usr/share/vulkan/icd.d/lvp_icd.x86_64.json",
        "/usr/share/vulkan/icd.d/lvp_icd.json",
    ]:
        if os.path.isfile(icd):
            env["VK_ICD_FILENAMES"] = icd
            break

    return env


def wine_rc_ok(rc: Optional[int]) -> bool:
    """Only a clean process exit proves a successful Wine run."""
    return rc == 0


CRASH_MARKER_RE = re.compile(
    r"\[\s*CRASH\s*\]|unhandled\s+exception|segmentation\s+fault|page\s+fault\s+on\s+(?:read|write)",
    re.IGNORECASE,
)
TESTS_SUMMARY_RE = re.compile(
    r"^\s*Tests:\s*(\d+)\s+passed\s*,\s*(\d+)\s+failed\b",
    re.IGNORECASE | re.MULTILINE,
)
ALT_TESTS_SUMMARY_RE = re.compile(
    r"^\s*(\d+)\s+tests?\s+passed\s*,\s*(\d+)\s+tests?\s+failed\b",
    re.IGNORECASE | re.MULTILINE,
)
RUNNING_COUNT_RE = re.compile(r"^\s*Running\s+(\d+)\s+tests?\.\.\.", re.IGNORECASE | re.MULTILINE)
WINE_NOISE_RE = re.compile(
    r"^(?:[0-9a-fA-F]{4}:)?(?:fixme|err|warn|trace|wine):",
    re.IGNORECASE,
)
LISTED_TEST_TAG_RE = re.compile(r"^\s*\[\s*(?:RUN|OK|FAILED|SKIP|EMPTY)\s*\]\s+([A-Za-z_][A-Za-z0-9_.:/-]*)")
LISTED_TEST_NAME_RE = re.compile(r"^\s*([A-Za-z_][A-Za-z0-9_.:/-]*)\s*$")


@dataclass
class SparkTestRunResult:
    ok: bool
    rc: int
    passed: int
    failed: int
    has_summary: bool
    crashed: bool
    detail: str
    stdout: str = ""
    stderr: str = ""


def find_exe(build_dir: Path, exe_name: str) -> Optional[Path]:
    """Return the path to a required Windows test executable, or None if missing."""
    candidate = build_dir / "bin" / exe_name
    return candidate if candidate.is_file() else None


def parse_listed_tests(output: str) -> list[str]:
    """Extract discovered test names from --list-tests or runner progress output."""
    if not output:
        return []
    tests: list[str] = []
    seen: set[str] = set()
    for raw_line in output.splitlines():
        line = raw_line.strip()
        if not line or line.startswith("===") or WINE_NOISE_RE.match(line):
            continue
        if line.lower().startswith(("usage:", "options:", "tests:", "assertions:", "duration:", "running ")):
            continue
        tag_match = LISTED_TEST_TAG_RE.match(line)
        if tag_match:
            name = tag_match.group(1)
        else:
            name_match = LISTED_TEST_NAME_RE.match(line)
            if not name_match:
                continue
            name = name_match.group(1)
        if name not in seen:
            seen.add(name)
            tests.append(name)
    return tests


def verify_listed_tests(rc: int, output: str, stderr: str = "") -> tuple[bool, int, str]:
    """Fail closed unless --list-tests exited cleanly and listed at least one test."""
    combined = f"{output or ''}\n{stderr or ''}"
    if CRASH_MARKER_RE.search(combined) or "TIMEOUT" in (stderr or ""):
        return False, 0, f"crash or timeout during --list-tests (rc={rc})"
    if not wine_rc_ok(rc):
        return False, 0, f"--list-tests exited non-zero (rc={rc})"
    running_matches = [int(n) for n in RUNNING_COUNT_RE.findall(output or "")]
    if running_matches and max(running_matches) <= 0:
        return False, 0, "discovered 0 tests"
    names = parse_listed_tests(output or "")
    count = len(names)
    if count <= 0:
        return False, 0, "discovered 0 tests from --list-tests output"
    return True, count, f"discovered {count} tests"


def list_spark_tests(tests_exe: Optional[Path | str], timeout: int = 60,
                     env: Optional[dict] = None) -> tuple[bool, int, str]:
    """Invoke SparkTests.exe --list-tests and fail closed on missing exe or 0 tests."""
    if tests_exe is None or not os.path.isfile(str(tests_exe)):
        return False, 0, "SparkTests.exe not found"
    rc, stdout, stderr = run_wine(str(tests_exe), ["--list-tests"], timeout=timeout, env=env)
    return verify_listed_tests(rc, stdout, stderr)


def parse_unit_test_summary(output: str, stderr: str = "") -> tuple[bool, int, int, bool]:
    """Parse an explicit SparkTests summary line and detect mid-stream crashes.

    Returns (has_summary, passed, failed, crashed). Mid-stream progress lines or
    assertion counts without an explicit test summary never count as a summary.
    """
    text = output or ""
    err_text = stderr or ""
    crashed = bool(CRASH_MARKER_RE.search(text) or CRASH_MARKER_RE.search(err_text) or "TIMEOUT" in err_text)
    matches = list(TESTS_SUMMARY_RE.finditer(text))
    if not matches:
        matches = list(ALT_TESTS_SUMMARY_RE.finditer(text))
    if not matches:
        return False, 0, 0, crashed
    passed_counts = [int(m.group(1)) for m in matches]
    failed_counts = [int(m.group(2)) for m in matches]
    # Preserve any non-zero failure across multiple summaries; use the final summary's pass count.
    return True, passed_counts[-1], max(failed_counts), crashed


def unit_test_counts(output: str) -> tuple[int, int]:
    """Read explicit test summary counts without letting stray lines fabricate a pass."""
    has_summary, passed, failed, crashed = parse_unit_test_summary(output)
    if not has_summary:
        return 0, 1 if crashed else 0
    if crashed:
        return passed, max(failed, 1)
    return passed, failed


def run_spark_tests(tests_exe: Optional[Path | str], args: Optional[list[str]] = None,
                    timeout: int = 300, env: Optional[dict] = None) -> SparkTestRunResult:
    """Run SparkTests.exe under Wine and require rc==0, an explicit summary, passed>0, failed==0."""
    if tests_exe is None or not os.path.isfile(str(tests_exe)):
        return SparkTestRunResult(
            ok=False,
            rc=-1,
            passed=0,
            failed=0,
            has_summary=False,
            crashed=False,
            detail="SparkTests.exe not found",
        )
    rc, stdout, stderr = run_wine(str(tests_exe), args or [], timeout=timeout, env=env)
    has_summary, passed, failed, crashed = parse_unit_test_summary(stdout, stderr)
    ok = wine_rc_ok(rc) and has_summary and not crashed and passed > 0 and failed == 0
    reasons: list[str] = []
    if not wine_rc_ok(rc):
        reasons.append(f"rc={rc}")
    if crashed:
        reasons.append("crash/timeout detected")
    if not has_summary:
        reasons.append("missing final test summary")
    elif passed <= 0:
        reasons.append("0 tests passed")
    if failed > 0:
        reasons.append(f"failed={failed}")
    detail = f"passed={passed} failed={failed} rc={rc}"
    if reasons:
        detail = f"{detail} ({'; '.join(reasons)})"
    return SparkTestRunResult(
        ok=ok,
        rc=rc,
        passed=passed,
        failed=failed,
        has_summary=has_summary,
        crashed=crashed,
        detail=detail,
        stdout=stdout,
        stderr=stderr,
    )


def run_wine(exe_path: str, args: list[str] = None, timeout: int = 60,
             env: dict = None, capture: bool = True) -> tuple[int, str, str]:
    """Run a .exe under Wine and return (returncode, stdout, stderr)."""
    if args is None:
        args = []
    if env is None:
        env = get_wine_env()

    if not HAS_WINE64:
        return -1, "", "wine64 not found in PATH"

    cmd = ["wine64", exe_path] + args
    try:
        result = subprocess.run(
            cmd, capture_output=capture, text=True,
            timeout=timeout, env=env, cwd=str(PROJECT_ROOT)
        )
        return result.returncode, result.stdout, result.stderr
    except subprocess.TimeoutExpired:
        return -1, "", "TIMEOUT"
    except Exception as e:
        return -1, "", str(e)


def run_wine_process(exe_path: str, args: list[str] = None,
                     env: dict = None) -> Optional[subprocess.Popen]:
    """Start a .exe under Wine as a background process."""
    if args is None:
        args = []
    if env is None:
        env = get_wine_env()

    if not HAS_WINE64:
        return None

    cmd = ["wine64", exe_path] + args
    try:
        return subprocess.Popen(
            cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
            text=True, env=env, cwd=str(PROJECT_ROOT)
        )
    except FileNotFoundError:
        return None


def read_output_nonblocking(proc: subprocess.Popen, timeout: float = 0.5) -> str:
    """Read available output from a process without blocking."""
    import selectors
    sel = selectors.DefaultSelector()
    sel.register(proc.stdout, selectors.EVENT_READ)
    output = []
    deadline = time.time() + timeout
    while time.time() < deadline:
        events = sel.select(timeout=max(0, deadline - time.time()))
        if not events:
            break
        for key, _ in events:
            line = key.fileobj.readline()
            if line:
                output.append(line)
            else:
                sel.unregister(key.fileobj)
                return "".join(output)
    sel.close()
    return "".join(output)


# ── Test phases ──────────────────────────────────────────────────────

def phase_prerequisites(build_dir: Path):
    """Phase 0: Verify prerequisites are available."""
    print("\n" + "=" * 60)
    print("[PHASE 0] Verifying Prerequisites")
    print("=" * 60)

    # Wine available?
    global HAS_WINE64
    HAS_WINE64 = shutil.which("wine64") is not None
    if HAS_WINE64:
        result = subprocess.run(["wine64", "--version"], capture_output=True, text=True, timeout=10)
        test("Wine64 installed", result.returncode == 0,
             result.stdout.strip(), "prerequisites")
    else:
        test("Wine64 installed", False, "wine64 not found in PATH", "prerequisites")

    # MinGW compiler?
    try:
        result = subprocess.run(["x86_64-w64-mingw32-g++", "--version"],
                                capture_output=True, text=True, timeout=10)
        test("MinGW-w64 compiler installed", result.returncode == 0,
             result.stdout.split('\n')[0], "prerequisites")
    except FileNotFoundError:
        test("MinGW-w64 compiler installed", False, "not found", "prerequisites")

    # Lavapipe available?
    lavapipe_found = any(
        os.path.isfile(p) for p in [
            "/usr/share/vulkan/icd.d/lvp_icd.x86_64.json",
            "/usr/share/vulkan/icd.d/lvp_icd.json",
        ]
    )
    test("Lavapipe (software Vulkan) available", lavapipe_found, "", "prerequisites")

    # DXVK
    dxvk_path = detect_dxvk()
    test("DXVK available (D3D11->Vulkan)", dxvk_path is not None,
         dxvk_path or "Not found — WineD3D fallback (slow)", "prerequisites")

    # Build artifacts exist?
    tests_exe = find_exe(build_dir, "SparkTests.exe")
    test("SparkTests.exe exists", tests_exe is not None,
         str(tests_exe or (build_dir / "bin" / "SparkTests.exe")), "prerequisites")

    engine_exe = find_exe(build_dir, "SparkEngine.exe")
    test("SparkEngine.exe exists", engine_exe is not None,
         str(engine_exe or (build_dir / "bin" / "SparkEngine.exe")), "prerequisites")

    editor_exe = find_exe(build_dir, "SparkEditor.exe")
    test("SparkEditor.exe exists", editor_exe is not None,
         str(editor_exe or (build_dir / "bin" / "SparkEditor.exe")), "prerequisites")


def phase_wine_setup():
    """Phase 1: Initialize Wine prefix and D3D translation layers."""
    print("\n" + "=" * 60)
    print("[PHASE 1] Wine Environment Setup")
    print("=" * 60)

    wine_run = str(PROJECT_ROOT / "tools" / "wine-run.sh")
    env = get_wine_env()
    if not HAS_WINE64:
        test("Wine prefix initialized", False, "Skipped: wine64 unavailable", "wine-setup")
        test("DXVK installed in Wine prefix", False, "Skipped: wine64 unavailable", "wine-setup")
        test("Wine environment info", False, "Skipped: wine64 unavailable", "wine-setup")
        return

    # Setup Wine prefix
    try:
        result = subprocess.run(
            [wine_run, "--setup-only"],
            capture_output=True, text=True, timeout=60, env=env
        )
        test("Wine prefix initialized", result.returncode == 0,
             result.stdout.strip()[-100:] if result.stdout else result.stderr[:200],
             "wine-setup")
    except Exception as e:
        test("Wine prefix initialized", False, str(e), "wine-setup")

    # Install DXVK into Wine prefix
    dxvk_ok = setup_dxvk(env)
    test("DXVK installed in Wine prefix", dxvk_ok,
         "D3D11->Vulkan->Lavapipe" if dxvk_ok else "Using WineD3D (slower)",
         "wine-setup")

    # Print environment info
    try:
        result = subprocess.run(
            [wine_run, "--info"],
            capture_output=True, text=True, timeout=30, env=env
        )
        if result.stdout:
            for line in result.stdout.strip().split('\n'):
                print(f"    {line}")
        test("Wine environment info", result.returncode == 0, "", "wine-setup")
    except Exception as e:
        test("Wine environment info", False, str(e), "wine-setup")


def phase_unit_tests(build_dir: Path):
    """Phase 2: Run the full unit test suite under Wine."""
    print("\n" + "=" * 60)
    print("[PHASE 2] Unit Tests Under Wine")
    print("=" * 60)

    if not HAS_WINE64:
        mark_skipped("Unit tests executable", "wine64 unavailable", "unit-tests")
        return

    tests_exe = find_exe(build_dir, "SparkTests.exe")
    if tests_exe is None:
        test("Unit tests executable", False, "SparkTests.exe not found", "unit-tests")
        return

    print("  Running SparkTests.exe under Wine (may take a few minutes)...")
    env = get_wine_env()
    # Enable Wine debug for D3D errors only
    env["WINEDEBUG"] = "err+d3d,err+d3d11,err+vulkan"

    run = run_spark_tests(
        tests_exe,
        ["--output-file", "Z:\\tmp\\spark-wine-tests.txt"],
        timeout=300,
        env=env,
    )

    lines = run.stdout.split('\n') if run.stdout else []

    test("Unit tests execute under Wine", wine_rc_ok(run.rc) and not run.crashed,
         f"rc={run.rc}" + (" (crash/timeout)" if run.crashed else ""), "unit-tests")
    test("Unit tests pass", run.ok, run.detail, "unit-tests")

    # Print last 30 lines of output for diagnostics
    if lines:
        print("  --- Test output (last 30 lines) ---")
        for line in lines[-30:]:
            if line.strip():
                print(f"    {line.rstrip()}")

    if run.stderr and "TIMEOUT" not in run.stderr:
        err_lines = [l for l in run.stderr.split('\n') if l.strip()][:10]
        if err_lines:
            print("  --- Wine stderr (first 10 lines) ---")
            for line in err_lines:
                print(f"    {line.rstrip()}")


def phase_engine_live(build_dir: Path):
    """Phase 3: Launch the engine with D3D11 graphics initialized."""
    print("\n" + "=" * 60)
    print("[PHASE 3] Engine Live Test (D3D11 via Wine)")
    print("=" * 60)

    engine_exe_path = find_exe(build_dir, "SparkEngine.exe")
    if not HAS_WINE64:
        test("Engine executable", False, "Skipped: wine64 unavailable", "engine-live")
        return
    if engine_exe_path is None:
        test("Engine executable", False, "SparkEngine.exe not found", "engine-live")
        return
    engine_exe = str(engine_exe_path)

    env = get_wine_env()
    env["WINEDEBUG"] = "fixme-all,err-all"

    # Use low resolution for faster software rendering
    engine_args = ["-test-frames", "60", "-window-size", "320x240"]

    # Test 1: Run engine for 60 frames and exit
    print("  Launching SparkEngine.exe -test-frames 60 -window-size 320x240...")
    start = time.time()
    proc = run_wine_process(engine_exe, engine_args, env=env)
    if proc is None:
        test("Engine launches under Wine", False, "wine64 unavailable", "engine-live")
        test("Engine initializes graphics subsystem", False, "wine64 unavailable", "engine-live")
        test("Engine completes 60 frames and exits", False, "wine64 unavailable", "engine-live")
        return

    max_wait = 180  # seconds (DXVK+Lavapipe ~3-30s, WineD3D ~120s+)

    while time.time() - start < max_wait:
        if proc.poll() is not None:
            break
        time.sleep(0.5)

    elapsed = time.time() - start

    # Read remaining output
    timed_out = proc.poll() is None
    if timed_out:
        proc.send_signal(signal.SIGTERM)
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()

    stdout = proc.stdout.read() if proc.stdout else ""
    rc = proc.returncode
    fatal_markers = (
        "initialization FAILED",
        "Failed to initialize",
        "Unhandled exception",
        "wine: Unhandled",
        "err:module:import_dll",
        "[FATAL]",
    )
    bad_marker = next((m for m in fatal_markers if m in stdout), None)
    clean_live_run = wine_rc_ok(rc) and not timed_out and bad_marker is None

    fps = 60 / elapsed if elapsed > 0 and clean_live_run else 0

    test("Engine launches under Wine", rc == 0 and not timed_out and bad_marker is None,
         f"rc={rc}, timed_out={timed_out}, {elapsed:.1f}s for 60 frames ({fps:.1f} FPS)", "engine-live")

    # GUI Subsystem:Windows app may not emit console stdout; fail closed on timeout, crash, or fatal/init error markers.
    test("Engine initializes graphics subsystem", clean_live_run,
         f"rc={rc}, timed_out={timed_out}, bad_marker={bad_marker}, {elapsed:.1f}s", "engine-live")

    # Check for clean frame-bounded shutdown without timeout or fatal markers.
    test("Engine completes 60 frames and exits", clean_live_run,
         f"rc={rc}, timed_out={timed_out}, bad_marker={bad_marker}, {elapsed:.1f}s, {fps:.1f} FPS", "engine-live")

    if stdout:
        print("  --- Engine output (last 20 lines) ---")
        for line in stdout.strip().split('\n')[-20:]:
            if line.strip():
                print(f"    {line.rstrip()}")

    # Test 2: Headless mode (with test-frames to auto-exit)
    print("\n  Launching SparkEngine.exe in headless mode (-test-frames 30)...")
    rc2, stdout2, stderr2 = run_wine(engine_exe, ["-headless", "-test-frames", "30"],
                                     timeout=30, env=env)
    headless_ok = rc2 == 0
    test("Engine headless mode works", headless_ok,
         f"rc={rc2}", "engine-live")

    if stdout2:
        print("  --- Headless output (last 10 lines) ---")
        for line in stdout2.strip().split('\n')[-10:]:
            if line.strip():
                print(f"    {line.rstrip()}")


def phase_editor_live(build_dir: Path):
    """Phase 4: Launch the editor with D3D11 + ImGui."""
    print("\n" + "=" * 60)
    print("[PHASE 4] Editor Live Test (D3D11 + ImGui via Wine)")
    print("=" * 60)

    editor_exe_path = find_exe(build_dir, "SparkEditor.exe")
    if not HAS_WINE64:
        test("Editor executable", False, "Skipped: wine64 unavailable", "editor-live")
        return
    if editor_exe_path is None:
        test("Editor executable", False, "SparkEditor.exe not found", "editor-live")
        return
    editor_exe = str(editor_exe_path)

    env = get_wine_env()
    env["WINEDEBUG"] = "fixme-all,err-all"

    frames = 30
    print(f"  Launching SparkEditor.exe --test-mode --test-frames {frames}...")
    start = time.time()
    proc = run_wine_process(editor_exe,
                            ["--test-mode", "--test-frames", str(frames)],
                            env=env)
    if proc is None:
        test("Editor launches under Wine", False, "wine64 unavailable", "editor-live")
        test("Editor initializes D3D11 + ImGui", False, "wine64 unavailable", "editor-live")
        test("Editor completes {0} frames".format(frames), False, "wine64 unavailable", "editor-live")
        return

    max_wait = 120

    while time.time() - start < max_wait:
        if proc.poll() is not None:
            break
        time.sleep(0.5)

    elapsed = time.time() - start

    timed_out = proc.poll() is None
    if timed_out:
        proc.send_signal(signal.SIGTERM)
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()

    stdout = proc.stdout.read() if proc.stdout else ""
    rc = proc.returncode
    fatal_markers = (
        "initialization FAILED",
        "Failed to initialize",
        "Unhandled exception",
        "wine: Unhandled",
        "err:module:import_dll",
        "[FATAL]",
    )
    bad_marker = next((m for m in fatal_markers if m in stdout), None)
    clean_live_run = wine_rc_ok(rc) and not timed_out and bad_marker is None
    fps = frames / elapsed if elapsed > 0 and clean_live_run else 0

    test("Editor launches under Wine", clean_live_run,
         f"rc={rc}, timed_out={timed_out}, {elapsed:.1f}s ({fps:.1f} FPS)", "editor-live")

    test("Editor initializes D3D11 + ImGui", clean_live_run,
         f"rc={rc}, timed_out={timed_out}, bad_marker={bad_marker}, {elapsed:.1f}s", "editor-live")

    test("Editor completes {0} frames".format(frames), clean_live_run,
         f"rc={rc}, timed_out={timed_out}, bad_marker={bad_marker}, {elapsed:.1f}s, {fps:.1f} FPS", "editor-live")

    if stdout:
        print("  --- Editor output (last 20 lines) ---")
        for line in stdout.strip().split('\n')[-20:]:
            if line.strip():
                print(f"    {line.rstrip()}")


def phase_stress_tests(build_dir: Path):
    """Phase 5: Stress test — push the engine to its limits and break things."""
    print("\n" + "=" * 60)
    print("[PHASE 5] Stress Tests — Breaking Things")
    print("=" * 60)

    engine_exe_path = find_exe(build_dir, "SparkEngine.exe")
    tests_exe_path = find_exe(build_dir, "SparkTests.exe")
    env = get_wine_env()
    if not HAS_WINE64:
        mark_skipped("Rapid start/stop (5 cycles)", "wine64 unavailable", "stress")
        mark_skipped("Single-frame exit", "wine64 unavailable", "stress")
        mark_skipped("Negative frame count handled", "wine64 unavailable", "stress")
        mark_skipped("Non-numeric frame count handled", "wine64 unavailable", "stress")
        mark_skipped("Multiple concurrent instances launch", "wine64 unavailable", "stress")
        mark_skipped("Concurrent instances exit cleanly", "wine64 unavailable", "stress")
        mark_skipped("Shuffled tests pass", "wine64 unavailable", "stress")
        mark_skipped("Extended 60-frame run", "wine64 unavailable", "stress")
        mark_skipped("Headless mode completes", "wine64 unavailable", "stress")
        return
    if engine_exe_path is None:
        mark_skipped("Rapid start/stop (5 cycles)", "SparkEngine.exe not found", "stress")
        mark_skipped("Single-frame exit", "SparkEngine.exe not found", "stress")
        mark_skipped("Negative frame count handled", "SparkEngine.exe not found", "stress")
        mark_skipped("Non-numeric frame count handled", "SparkEngine.exe not found", "stress")
        mark_skipped("Multiple concurrent instances launch", "SparkEngine.exe not found", "stress")
        mark_skipped("Concurrent instances exit cleanly", "SparkEngine.exe not found", "stress")
        mark_skipped("Shuffled tests pass", "SparkEngine.exe not found", "stress")
        mark_skipped("Extended 60-frame run", "SparkEngine.exe not found", "stress")
        mark_skipped("Headless mode completes", "SparkEngine.exe not found", "stress")
        return
    engine_exe = str(engine_exe_path)

    # Low-res args for faster software rendering
    lo = ["-window-size", "320x240"]

    # Stress test 1: Rapid start/stop cycles
    print("\n  [5a] Rapid engine start/stop (5 cycles)...")
    crash_count = 0
    for i in range(5):
        rc, _, _ = run_wine(engine_exe, ["-test-frames", "3"] + lo, timeout=60, env=env)
        if not wine_rc_ok(rc):
            crash_count += 1
    test("Rapid start/stop (5 cycles)", crash_count == 0,
         f"crashes={crash_count}/5", "stress")

    # Stress test 2: Zero-frame exit
    print("  [5b] Zero-frame edge case...")
    rc, stdout, _ = run_wine(engine_exe, ["-test-frames", "1"] + lo, timeout=30, env=env)
    test("Single-frame exit", rc == 0,
         f"rc={rc}", "stress")

    # Stress test 3: Run with intentionally bad arguments
    print("  [5c] Bad arguments handling...")
    rc, stdout, stderr = run_wine(engine_exe, ["-test-frames", "-1"], timeout=10, env=env)
    test("Negative frame count handled", rc == 0,
         f"rc={rc} (should treat as 0 = infinite, or exit cleanly)", "stress")

    rc, stdout, stderr = run_wine(engine_exe, ["-test-frames", "notanumber"],
                                  timeout=10, env=env)
    test("Non-numeric frame count handled", rc == 0,
         f"rc={rc}", "stress")

    # Stress test 4: Concurrent instances
    print("  [5d] Concurrent engine instances (3 simultaneous)...")
    procs = []
    for i in range(3):
        p = run_wine_process(engine_exe, ["-test-frames", "30"] + lo, env=env)
        if p is not None:
            procs.append(p)
    time.sleep(5)

    alive_count = sum(1 for p in procs if p.poll() is None)
    test("Multiple concurrent instances launch", alive_count >= 1,
         f"{alive_count}/3 still running after 5s", "stress")

    # Wait for all to finish
    for p in procs:
        try:
            p.wait(timeout=60)
        except subprocess.TimeoutExpired:
            p.kill()
    exit_codes = [p.returncode for p in procs]
    ok_count = sum(1 for rc in exit_codes if wine_rc_ok(rc))
    test("Concurrent instances exit cleanly", ok_count >= 1,
         f"exit codes: {exit_codes}", "stress")

    # Stress test 5: Run tests in shuffle mode
    if tests_exe_path is None:
        mark_skipped("Shuffled tests pass", "SparkTests.exe not found", "stress")
    else:
        print("  [5e] Shuffled test execution...")
        shuffle_run = run_spark_tests(tests_exe_path, ["--shuffle", "42"],
                                      timeout=300, env=env)
        test("Shuffled tests pass", shuffle_run.ok, shuffle_run.detail, "stress")

    # Stress test 6: Long-running test (60 frames at low res)
    print("  [5f] Extended run (60 frames at 320x240)...")
    start = time.time()
    rc, stdout, _ = run_wine(engine_exe, ["-test-frames", "60"] + lo,
                             timeout=180, env=env)
    elapsed = time.time() - start
    fps = 60 / elapsed if elapsed > 0 and wine_rc_ok(rc) else 0
    test("Extended 60-frame run", wine_rc_ok(rc),
         f"rc={rc}, {elapsed:.1f}s, {fps:.1f} FPS", "stress")

    # Stress test 7: Headless stress
    print("  [5g] Headless mode stability...")
    rc, stdout, _ = run_wine(engine_exe, ["-headless", "-test-frames", "30"], timeout=30, env=env)
    test("Headless mode completes", rc == 0,
         f"rc={rc}", "stress")


def phase_break_it(build_dir: Path):
    """Phase 6: Intentionally try to break things — edge cases and abuse."""
    print("\n" + "=" * 60)
    print("[PHASE 6] BREAKING THINGS")
    print("=" * 60)

    engine_exe_path = find_exe(build_dir, "SparkEngine.exe")
    editor_exe_path = find_exe(build_dir, "SparkEditor.exe")
    env = get_wine_env()
    if not HAS_WINE64:
        mark_skipped("Engine handles SIGKILL during init", "wine64 unavailable", "break")
        mark_skipped("Engine handles SIGTERM gracefully", "wine64 unavailable", "break")
        mark_skipped("Engine with fresh Wine prefix", "wine64 unavailable", "break")
        mark_skipped("Engine handles missing Vulkan gracefully", "wine64 unavailable", "break")
        mark_skipped("Editor survives rapid start/kill cycles (5x)", "wine64 unavailable", "break")
        mark_skipped("Simultaneous engine+editor", "wine64 unavailable", "break")
        return
    if engine_exe_path is None:
        mark_skipped("Engine handles SIGKILL during init", "SparkEngine.exe not found", "break")
        mark_skipped("Engine handles SIGTERM gracefully", "SparkEngine.exe not found", "break")
        mark_skipped("Engine with fresh Wine prefix", "SparkEngine.exe not found", "break")
        mark_skipped("Engine handles missing Vulkan gracefully", "SparkEngine.exe not found", "break")
        mark_skipped("Editor survives rapid start/kill cycles (5x)", "SparkEngine.exe not found", "break")
        mark_skipped("Simultaneous engine+editor", "SparkEngine.exe not found", "break")
        return
    engine_exe = str(engine_exe_path)

    lo = ["-window-size", "640x480"]

    # Break test 1: Kill during initialization
    print("\n  [6a] Kill during initialization...")
    proc = run_wine_process(engine_exe, ["-test-frames", "1000"] + lo, env=env)
    if proc is None:
        mark_skipped("Engine handles SIGKILL during init", "wine process failed to launch", "break")
        mark_skipped("Engine handles SIGTERM gracefully", "wine process failed to launch", "break")
        mark_skipped("Engine with fresh Wine prefix", "wine process failed to launch", "break")
        mark_skipped("Engine handles missing Vulkan gracefully", "wine process failed to launch", "break")
        mark_skipped("Editor survives rapid start/kill cycles (5x)", "wine process failed to launch", "break")
        mark_skipped("Simultaneous engine+editor", "wine process failed to launch", "break")
        return
    time.sleep(0.5)  # Kill mid-init
    was_running = proc.poll() is None
    if was_running:
        proc.kill()
    try:
        rc = proc.wait(timeout=10)
        terminated = True
    except subprocess.TimeoutExpired:
        rc = None
        terminated = False
    test("Engine handles SIGKILL during init", terminated and (was_running or wine_rc_ok(rc)),
         f"rc={rc} (was_running={was_running}, terminated={terminated})", "break")

    # Break test 2: SIGTERM during rendering
    print("  [6b] SIGTERM during rendering...")
    proc = run_wine_process(engine_exe, ["-test-frames", "1000"], env=env)
    if proc is None:
        mark_skipped("Engine handles SIGTERM gracefully", "wine process failed to launch", "break")
        return
    time.sleep(3)  # Let it start rendering
    proc.send_signal(signal.SIGTERM)
    try:
        rc = proc.wait(timeout=10)
        test("Engine handles SIGTERM gracefully", rc is not None,
             f"rc={rc}", "break")
    except subprocess.TimeoutExpired:
        proc.kill()
        test("Engine handles SIGTERM gracefully", False,
             "Had to SIGKILL after SIGTERM", "break")

    # Break test 3: Corrupt Wine prefix (create then test)
    print("  [6c] Engine resilience with minimal Wine prefix...")
    bad_env = env.copy()
    bad_env["WINEPREFIX"] = os.path.join(tempfile.gettempdir(), "spark-bad-wineprefix")
    rc, stdout, stderr = run_wine(engine_exe, ["-test-frames", "5"],
                                  timeout=20, env=bad_env)
    test("Engine with fresh Wine prefix", rc == 0,
         f"rc={rc}", "break")

    # Break test 4: No Vulkan ICD (force DXVK failure)
    print("  [6d] Force Vulkan ICD failure...")
    no_vk_env = env.copy()
    no_vk_env["VK_ICD_FILENAMES"] = "/nonexistent/path/fake_icd.json"
    rc, stdout, stderr = run_wine(engine_exe, ["-test-frames", "5"],
                                  timeout=15, env=no_vk_env)
    test("Engine handles missing Vulkan gracefully", rc == 0,
         f"rc={rc} (may fallback to WineD3D or NullRHI)", "break")

    # Break test 5: Editor with extreme frame count
    if editor_exe_path is None:
        mark_skipped("Editor survives rapid start/kill cycles (5x)", "SparkEditor.exe not found", "break")
    else:
        editor_exe = str(editor_exe_path)
        print("  [6e] Editor rapid start/kill cycle...")
        launch_failures = 0
        hang_count = 0
        crash_count = 0
        for i in range(5):
            proc = run_wine_process(editor_exe,
                                    ["--test-mode", "--test-frames", "3"],
                                    env=env)
            if proc is None:
                launch_failures += 1
                continue
            try:
                rc = proc.wait(timeout=15)
                if not wine_rc_ok(rc):
                    crash_count += 1
            except subprocess.TimeoutExpired:
                hang_count += 1
                proc.kill()
                try:
                    proc.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    pass
        test("Editor survives rapid start/kill cycles (5x)",
             launch_failures == 0 and hang_count == 0 and crash_count == 0,
             f"launch_failures={launch_failures}, hangs={hang_count}, crashes={crash_count}",
             "break")

    # Break test 6: Simultaneous engine + editor
    print("  [6f] Simultaneous engine + editor launch...")
    if editor_exe_path is None:
        mark_skipped("Simultaneous engine+editor", "SparkEditor.exe not found", "break")
        return
    editor_exe = str(editor_exe_path)
    p1 = run_wine_process(engine_exe, ["-test-frames", "30"], env=env)
    p2 = run_wine_process(editor_exe,
                          ["--test-mode", "--test-frames", "30"],
                          env=env)
    if p1 is None or p2 is None:
        for p in (p1, p2):
            if p is not None:
                p.kill()
                try:
                    p.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    pass
        mark_skipped("Simultaneous engine+editor", "engine or editor launch failed", "break")
        return

    time.sleep(5)
    p1_alive = p1.poll() is None
    p2_alive = p2.poll() is None

    p1_timed_out = False
    p2_timed_out = False
    for idx, p in enumerate((p1, p2)):
        try:
            p.wait(timeout=30)
        except subprocess.TimeoutExpired:
            if idx == 0:
                p1_timed_out = True
            else:
                p2_timed_out = True
            p.kill()
            try:
                p.wait(timeout=5)
            except subprocess.TimeoutExpired:
                pass

    both_ok = (not p1_timed_out and not p2_timed_out
               and wine_rc_ok(p1.returncode) and wine_rc_ok(p2.returncode))
    test("Simultaneous engine+editor", both_ok,
         f"engine_rc={p1.returncode} (alive={p1_alive}, timeout={p1_timed_out}), "
         f"editor_rc={p2.returncode} (alive={p2_alive}, timeout={p2_timed_out})", "break")


# ── Summary ──────────────────────────────────────────────────────────

def print_summary(report_path: Optional[str | Path] = None) -> bool:
    print("\n" + "=" * 60)
    print("WINDOWS LIVE TEST SUMMARY")
    print("=" * 60)

    passed = sum(1 for r in results if r.passed)
    failed = sum(1 for r in results if not r.passed)
    total = len(results)

    # Group by phase
    phases = {}
    for r in results:
        phase = r.phase or "general"
        if phase not in phases:
            phases[phase] = []
        phases[phase].append(r)

    for phase, tests in phases.items():
        phase_passed = sum(1 for t in tests if t.passed)
        phase_total = len(tests)
        print(f"\n  [{phase}] {phase_passed}/{phase_total} passed")
        for t in tests:
            status = "PASS" if t.passed else "FAIL"
            print(f"    [{status}] {t.name}")

    print(f"\n  TOTAL: {total}  PASSED: {passed}  FAILED: {failed}")

    if failed > 0:
        print(f"\n  FAILURES ({failed}):")
        for r in results:
            if not r.passed:
                print(f"    - {r.name}: {r.detail}")

    # Write JSON report
    out_path = Path(report_path) if report_path is not None else (
        Path(tempfile.gettempdir()) / "spark-windows-wine-test" / "report.json"
    )
    out_path.parent.mkdir(parents=True, exist_ok=True)
    report = {
        "total": total, "passed": passed, "failed": failed,
        "tests": [{"name": r.name, "passed": r.passed,
                    "detail": r.detail, "phase": r.phase} for r in results]
    }
    out_path.write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(f"\n  Report: {out_path}")

    return total > 0 and failed == 0


# ── Main ─────────────────────────────────────────────────────────────

def main():
    parser = argparse.ArgumentParser(
        description="Run SparkEngine Windows (MinGW) live tests under Wine."
    )
    parser.add_argument(
        "--build-dir",
        default="build/linux-mingw-release",
        help="Build directory containing bin/*.exe outputs.",
    )
    args = parser.parse_args()
    build_dir = Path(args.build_dir)

    build_dir = build_dir.resolve() if not build_dir.is_absolute() else build_dir

    print("=" * 60)
    print("SparkEngine Windows Live Test Suite (Wine)")
    print("=" * 60)
    print(f"  Build dir: {build_dir}")
    print(f"  Project:   {PROJECT_ROOT}")

    phase_prerequisites(build_dir)
    phase_wine_setup()
    phase_unit_tests(build_dir)
    phase_engine_live(build_dir)
    phase_editor_live(build_dir)
    phase_stress_tests(build_dir)
    phase_break_it(build_dir)

    success = print_summary()
    sys.exit(0 if success else 1)


if __name__ == "__main__":
    main()
