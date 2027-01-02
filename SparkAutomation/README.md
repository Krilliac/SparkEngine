# SparkAutomation

SparkAutomation supervises a child runtime, captures its output, checks exit codes,
screenshots and log expectations, and writes UTF-8 JSON and JUnit reports. Windows
arguments enter through `wmain` and launch through `CreateProcessW`. Log inspection
streams the complete file in 64 KiB chunks, retains a 12,000-byte diagnostic tail,
and matches expectations across chunk boundaries.

To verify a minimal installed public SDK, run the following from a shell with the
matching compiler toolchain and CMake on `PATH`.

```powershell
SparkAutomation --verify-installed-game-sdk --engine-build-dir <engine-build> --repo-root <source-root> --scratch-dir <fresh-scratch> --config Release --json-report <result.json> --junit-report <result.xml>
```

The verifier installs only the `game-sdk` component into `<fresh-scratch>/game-sdk`,
requires its public umbrella header and CMake package, rejects `include/SparkEngine`,
and configures and builds `EmptyProject` and `SparkGameFPS` against that installation.
It requires a nonempty module binary and `.sparkabi` sidecar for each module. Repeat
`--module EmptyProject` or `--module SparkGameFPS` to select the modules explicitly.
The default timeout is 600 seconds per CMake process. `--timeout-ms` overrides it.
Existing verifier build, SDK, or log directories are rejected to preserve prior
artifacts and ensure that the installation begins cleanly. Reports must use
distinct paths outside the verifier artifact directories.
The verifier refuses to overwrite existing files under the source or engine build trees.

`--json` and `--junit` remain supported aliases for `--json-report` and
`--junit-report`. Exit codes are 0 for success, 1 for a failed verification, 2 for
invalid input or a missing prerequisite, and 3 when a report cannot be written.

The black-box contract suite accepts `SPARK_AUTOMATION_TEST_ROOT` for environments
where Python's private temporary-directory ACLs prevent test access. It creates and
cleans unique child directories beneath that explicitly selected root. Its CMake
fixtures verify the supervisor's orchestration. Verifying the actual engine and
modules requires a freshly built engine installation.
