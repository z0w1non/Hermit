# Selective test execution

## Speed measurements

Run `./scripts/measure-validation-speed.ps1 -Target build -Repeat 2 -CacheStats`
to measure launcher wall time and changes in ccache counters. Counters are
shared with other processes and are never reset. Use `-SerialSteps` with
`build` or `build-tests` for approximate intervals between CMake output
markers. These include output and scheduling overhead and do not represent
parallel build timings. The script uses the project launcher and leaves the
default build settings unchanged.

After a full CTest run, `./scripts/report-test-timings.ps1 -SaveSnapshot`
stores timing data in the ignored build directory. Run with `-CompareSnapshot`
after another comparable run to see changed, added, and missing cases. Partial
test runs produce partial snapshots. Use `-SelfTest` to check both scripts.

For a focused benchmark, use `./build.ps1 benchmark -BenchmarkGroup media`,
`escape`, or `lookup`. The default is `all`. The process measurement script
accepts the same groups through `-Group`.

## Windows executable footprint

After `.\build.ps1 build` and `.\build.ps1 test`, run
`.\scripts\report-executable-footprint.ps1 -RequireDistribution -SaveSnapshot`.
The report reads the generated Unix Makefiles target rules and compares them with
the files in `build-network`. It reports unbuilt targets, targets excluded from
the default build, and unregistered executables or DLLs. Review unregistered
files before removing anything. The script never deletes them.

`-InspectPe` adds PE section sizes and recursively inspects toolchain DLL imports
with project-local objdump. `-RequireDistribution` also checks the manifest
artifacts and rejects unresolved imports. Distribution bytes include the CLI,
SDK DLL and resolved toolchain DLLs once each. Windows system DLLs, licenses,
archives and installer overhead are excluded. Section sizes are PE virtual sizes
and need not sum to the on-disk file size. Dynamic loads need separate review.

`-CompareLatest -RequireDistribution` compares target and distribution sizes
against the most recent saved snapshot in the ignored build directory. Use
`-Json` for machine-readable output and `-SelfTest` for parser and comparison
checks. Compare snapshots from the same build configuration and toolchain.
Use `-CompareSnapshot <file> -RequireDistribution` to compare a downloaded CI
footprint report. Windows CI retains the report as an artifact for 14 days.

Run `./scripts/check-windows-sdk-exports.ps1` after building the SDK to check
the v1 PE export. The C ABI layout assertions compile with `build.ps1 test`.
Use `./scripts/summarize-validation.ps1 [-InspectPe]` for a concise local summary.
The last CTest log and validation records can be partial or stale.

The distribution manifest is `scripts/distribution-manifest.psd1`. The CLI smoke
stages only the application and its toolchain imports. The SDK is checked by
`.\build.ps1 test-package` and the full CTest suite. Test and benchmark targets
remain excluded from the default build. Use `test-affected`, `build-replay`,
or `benchmark -BenchmarkGroup <group>` for selected development work. Release
strip remains enabled by default through `HERMIT_STRIP_RELEASE`.

The package test also stages the installed SDK DLL and a C consumer alongside the CLI, resolves their transitive PE imports, and loads and releases the SDK with the development PATH removed. Runtime package metadata checks exclude the project DLL.

## Compact validation

Use `.\build.ps1 test-affected -TestTargets hermit_test_core -Compact` for concise
feedback. The launcher still runs the requested targets and preserves the exit code.
Use `-Compact` with `build`, `test`, or the two check targets as needed. Omit it
when detailed diagnostics are required. Compact output omits arbitrary log text.

Run `./scripts/plan-validation.ps1 -Phase Edit` to suggest commands from the
working tree, or use `-Paths` for explicit paths. `-Phase Final` recommends full
validation for production code and tooling changes. Test-only C++ changes can
use their mapped test executables at Final, provided the mapping is known.
Unmapped tests and mixed production changes still require full validation.
Review suggestions against the actual
behavior and required gates. The script never executes the suggested commands.

Add `-Record` to compact validation to store a summary in the ignored build
directory. `./scripts/check-validation-record.ps1 -Target test` checks for a
matching successful record. Records are advisory. Runtime state, ignored inputs,
and external services may change independently. Requested tests always run.
Use `-Measure` with compact validation to compare captured and summary character
counts. These counts do not measure Codex tokens or quota consumption.

Run the self-tests for changed validation scripts with `-SelfTest` on
`scripts/invoke-compact-validation.ps1`, `scripts/check-validation-record.ps1`,
`scripts/plan-validation.ps1`, and `scripts/check-markdown.ps1`.
Use `./scripts/check-markdown.ps1 -Paths docs/TESTING.md` for local links and
table columns in changed documents. Anchor validity and external links still
require separate review.

Run `.\\build.ps1 benchmark` to build and run the Release benchmark. After building,
run `.\\scripts\\measure-media-benchmark.ps1 -Runs 3` to sample the benchmark process
peak working set and report the media and JSON timings. Keep the build configuration
and workload identical for comparisons. The process peak includes all benchmark
cases and fixture storage. Video multipart lengths may vary with the generated UUID.
The benchmark also compares fixed-field lookup, JSON lookup, request ownership,
and LRU cycles. Lookup and ownership comparisons verify matching checksums or
payloads. The counting allocator covers string storage only.

For URL validation and fragmented stream framing, use
`.\build.ps1 benchmark -BenchmarkGroup transport`. SDK contract, example,
reference and compatibility checks run through
`node tools/check_dll_documentation.cjs`. Compare a saved release contract with
`node tools/check_sdk_compatibility.cjs <contracts-directory>`.
SDK 契約検査は validator が扱う JSON Schema keyword を確認し、未対応の keyword や encoding の追加を拒否する。

  `.\build.ps1 test-package` also exercises all SDK examples against
  rejecting loopback endpoints. It checks request dispatch, with two expected
  preflight rejections for authenticated HTTPS-only Ollama cloud operations.
  This check does not validate successful responses or live backend behavior.

The `measure-stream-test-memory.ps1` script also accepts `stream-cancel`,
`stream-failure`, `video`, and `openpi` scenarios. Build the test targets first.
Short tests can finish between samples. Use `report-test-timings.ps1 -SelfTest`
to check the timing parser with synthetic logs.

The `hermit_test_library` module loads the actual shared library with Boost.DLL and exercises it against a local loopback server. The full CTest suite also runs `hermit_library_package`, which installs the package and builds an independent consumer. Both require the project toolchain and workspace write access.

The package test compiles and runs the distributed SDK guide and quickstart examples against loopback. It also compiles the C and C++ snippets from the installed API reference, supplying the surrounding context for partial C++ snippets.

When Python 3 is available, CTest also runs `hermit_api_inventory_tests`. It checks the API inventory references against the built Google Test listings and executes the distinct referenced tests. To run the check separately, use `python scripts/check-api-test-execution-list.py <build-directory>/api-inventory-tests-<config>.txt --run` with the project toolchain on PATH. The manifest lists current CMake targets. This verifies test execution and registration, while live behavior remains covered by the separate backend probes.

Run `.\build.ps1 test-integration-gates` to verify the CLI inventory and HTTP dispatch
gates against isolated copies. The test removes an inventory entry and adds an unmatched
dispatch mode, then checks that each gate rejects its mutation. It also checks residual
backend reference detection against matching and unrelated names. The temporary copy is
removed after the test. MSYS2 and project-local write access are required.

Run `pwsh -NoProfile -File scripts/measure-adapter-prototype.ps1` to measure a fresh
standalone prototype build and test without compiler caching. It verifies that no
production core objects were built and removes its temporary build tree. The elapsed
time includes configuration and launcher overhead.

For offline backend replay, run `.\build.ps1 build-replay` with project-local MSYS2 permissions.
The excluded-from-all `hermit_backend_replay` target emits fixed synthetic request and response
records without connecting to a server. Run `scripts/test-backend-replay.ps1` with
`-PreviousExecutable` and `-CurrentExecutable` pointing to captures built against the two
revisions. Both executables must use the same `tools/backend_replay.cpp` scenarios and compatible
internal APIs. The script compares records through `compare-backend-replay.ps1` and removes
its temporary files. Differences require review. An empty result means the captured fields agree
for these scenarios only. No credentials or live backend are used. Each changed path
is labelled as request, outcome, output, call-count or manual-review. These labels
identify what to inspect and do not establish backward compatibility.
Outcome transitions also receive a breaking-candidate or conditional-review label
when a known result changes in a relevant direction. Other changes require manual
review. The labels do not change the behavior of `-FailOnDifference`.
Pass `-FailOnDifference` to the comparison scripts to make a difference fail the invocation.
Run `scripts/compare-backend-replay.ps1 -SelfTest` to verify the JSON comparator.
It compares object keys ordinally, preserves array order and compares numbers by exact
decimal value. Duplicate keys, invalid Unicode surrogates, nesting beyond 128 levels
and exponents longer than nine digits are rejected. `-IgnorePath` accepts JSON Pointer
paths and excludes their subtrees from comparison while still validating the input.
Use `-VerifyScenarios` with `test-backend-replay.ps1` to check the current scenario outcomes
and single-call behavior. Omit it when an older revision is expected to differ.

To build and compare revisions automatically, run
`scripts/compare-backend-revisions.ps1 -Base HEAD` with MSYS2, project-local write and runtime
permissions. It archives the selected revision under `build-network`, overlays the capture
scenarios and builds both versions. Revisions must provide the public adapter entry points used
by the scenarios. Review the reported paths for intentional changes. Temporary builds are
removed after comparison. The script does not modify the Git worktree.

Windows CLI の設定と出力切断を確認する場合は、`.\build.ps1 build` の後に
`scripts/test-cli-isolation.ps1` を実行します。project-local runtime と loopback の権限を初回から含めます。
一時ディレクトリの INI と CLI の優先順位、設定無効化、閉じた stdout の終了状態、
loopback stream の停止を子プロセスで確認します。環境変数の変更は子プロセスに限定します。

## Current validation scope

Choose checks by impact. Compare the Edit and Final suggestions with the actual
diff. Extend coverage when the affected code cannot be isolated.

| Change | Validation |
| --- | --- |
| Documentation only | Review the changed sections and affected references, run `scripts/check-markdown.ps1` and `git diff --check`, and verify anchors. Review the whole document for structural changes. Retain applicable inventory and generated documentation checks. |
| Isolated implementation | Run the mapped modules with `test-affected`. Include parser, request and response regressions for backend changes. |
| CLI or HTTP dispatch | Test accepted and rejected inputs and runtime behavior. Run `check-cli-option-inventory` for option/API inventories or work estimates and `check-runtime-dispatch` for changes to the HTTP condition or handlers in `ExceptionSafeMain`. |
| DLL contracts or examples | Run relevant SDK regressions and compile changed examples on Windows. Update operation descriptions and regenerate with `tools/generate_dll_operation_reference.cjs`, then run `node tools/generate_dll_operation_reference.cjs --check` for operation changes. Sync management actions with `tools/generate_dll_actions.cjs`. Run `node tools/check_dll_documentation.cjs` for DLL documentation. Doxygen uses `library/Doxyfile`. |
| Shared code, broad changes or release | Cover all consumers of shared headers. Run full tests for uncertain impact, broad changes and releases, with applicable smoke and distribution checks. |

現在の開発・検証対象は Windows x64/MSYS2/GCC です。Linux/macOS bootstrap command と CI workflow は source として保持しますが、非 Windows 環境の用意と実測はユーザー指示により無期限保留です。再開指示があるまで POSIX package manager を実行せず、POSIX build/runtime を検証済みと記載しません。保留状態は [`ISS-040`](ISSUES.md#未解決課題) を参照してください。

**Toolchain rule:** Every operation that starts Make, CMake, CTest, or a compiler—including checks, profiling, and diagnostics—must start through the project launcher (`<launcher> <target>`), including after opening a new shell or resuming work. Do not run `toolchain-info` as a preflight at the start or resumption of a work session: each launcher invocation prepares and selects its toolchain. Run `toolchain-info` only after installing/updating the toolchain or when diagnosing its selected paths and versions. If a launcher fails, record its exit code and reason; do not fall back to host-PATH tools. Add a launcher target/parameter when a diagnostic needs an invocation it does not expose. Historical raw `make` commands in [`docs/ISSUE_HISTORY.md`](ISSUE_HISTORY.md) are records, not current instructions.

Project-level permanent command approvals are listed in [`APPROVED_COMMANDS.md`](APPROVED_COMMANDS.md), with an exact prefix and bounded scope. A one-time approval is not added to that list. The user has authorized loopback tests in this workspace; apply that authorization when preparing the initial operation and do not ask again.

Before a test or standalone CLI smoke, select its exact targets and operation, identify whether it uses loopback or project-local runtime files, and prepare the invocation with all required permissions. For a Windows launcher, start the invocation with `require_escalated` and include MSYS2 startup plus generated-directory writes under the project workdir. If the selected test or smoke uses loopback, include `127.0.0.1` bind/connect access in the invocation and its justification. For a standalone Windows CLI smoke, include required project-local runtime/file access as well. Do not run a permission-limited probe first or start unless the invocation can carry every required permission.

When launching a Windows executable from the build directory, include the project-local `.tools/msys64/ucrt64/bin` and `.tools/msys64/usr/bin` directories in that process's `PATH` so the GCC runtime DLLs resolve. `build.ps1` configures this path for build/test child processes; a separate CLI process does not inherit it. Runtime DLLs are not copied into the application output. This local smoke setup is not a packaging recipe; distribution requires the license review in [`DEPENDENCIES.md`](DEPENDENCIES.md).

After `.\build.ps1 build`, run `scripts/test-windows-distribution.ps1` with project-local runtime and file permissions. It inspects PE imports, stages the executable and toolchain DLLs under the build directory, and checks help, offline wire inspection and invalid-input exit behavior without the development PATH. It removes the temporary staging directory afterward. This checks local startup and static imports; dynamic loads and redistribution licensing require separate verification. Windows runtime notice guidance is in [THIRD_PARTY_NOTICES.md](../THIRD_PARTY_NOTICES.md).

If a permission request is rejected or the operation reports a permission failure, follow the platform decision and report the confirmed blocker and its impact. Keep listeners and clients on `127.0.0.1`. If automatic approval review rejects the request, stop without changing execution paths. The project command list does not bypass platform controls; automatic review is not human authorization. Record task-relevant impact and confirmed evidence in `ISSUES.md` or the specialist document.

If MSYS2 `bash.exe` fails before its command runs with `NtCreateDirectoryObject(\BaseNamedObjects\msys-2.0S...) ... 0xC0000022`, treat it as process/container access denial while MSYS2 initializes its Windows object namespace. It is not evidence of a missing package or a pacman/mirror failure: do not start `pacman -Syu`, change filesystem ACLs, or switch to host tools to address this signature. Include MSYS2 startup and project-workdir permissions from the first invocation of each independently selected launcher operation.

For Windows toolchain installation/update or path/version diagnosis, run:

```powershell
.\build.ps1 toolchain-info
```

POSIX `toolchain-info` command (reference only while non-Windows work is deferred):

```sh
bash ./bootstrap-posix-toolchain.sh toolchain-info
```

Hermit keeps test files in separate Google Test executables so a local change can rerun only relevant modules. The build target and CTest name are `hermit_test_<module>`, derived from `test_<module>.cpp`. In the current Windows scope, use `.\build.ps1 test` to build and run every module or `test-affected` to select modules. POSIX launcher commands remain reference material only while ISS-040 is on hold.

CTest runs up to four modules concurrently by default, bounded by the build job count. Set `CTEST_JOBS=1` in the process environment for a serial run. Each module uses its own working and temporary directories under `build-network/test-work` in the default build tree. Do not run multiple CTest invocations against the same build tree concurrently.

Use `.\build.ps1 test-package` to build the shared library and run the installed-package consumer test alone. The full `test` target still includes this test. Google Test filters that match no cases fail the selected module. Filters do not apply to the standalone library test executable.

The installed SDK package test also checks invalid input across operation and action routes. The SDK validator and DLL must reject each case before any loopback request is received. The generated boundary cases cover unknown fields and actions, conflicting bodies, duplicate JSON keys, and timeouts. Required body fields are also omitted in published examples. Generic HTTP stream and WebSocket examples exercise both completion and cancellation.

The package loopback also exercises the vLLM Responses background lifecycle through the DLL, including retrieval after cancellation and rejection of mismatched response IDs and cancellation statuses. This fixture checks client behavior without requiring a running vLLM server. Transport tests verify that an interrupted or timed-out stream reports a backend error after partial output.

The package gate checks the generated request schemas for supported validator keywords and resolvable references. Compatibility tests cover both widened responses and strengthened guarantees.

Run `scripts/measure-test-validation.ps1` for separate `build-tests` launcher elapsed time, test launcher elapsed time and CTest wall time. The test launcher performs an incremental build before running CTest. Add `-Serial` for a serial comparison. Run `scripts/report-test-timings.ps1` after CTest to rank modules and successful Google Test cases from the latest CTest log. Parallel module durations overlap. Keep build configuration and cache state comparable when measuring.

When a requested test target is absent from an existing build tree, `test-affected` first reconfigures CMake to discover newly added test files. An unknown target still fails the build.

Loopback runtime tests connect only to `127.0.0.1`; do not redirect them to an external service or network host.

`check-cli-option-inventory` validates registered CLI options, direct Config bindings, recognized GTest references, backend API operation ID uniqueness, current operation count after excluding retired duplicate rows, the planned CLI option total against the counted source options, and the API/CLI totals recorded in `DEVELOPMENT_PLAN.md`. In the current Windows scope, run `.\build.ps1 check-cli-option-inventory` after changing an option/API inventory or the work estimate. The POSIX equivalent remains documented for possible future resumption.

### Toolchain and package setup

Windows launcher invocations prepare and select Make, CMake, compiler, and test runner from the repository's `.tools/msys64/`. `pacman -Syu` runs only after `pacman -Q` reports one or more required packages missing; a package query or MSYS2 startup error aborts bootstrap. POSIX launchers use apt/Homebrew but are not part of the current execution scope. Do not rely on a previously initialized shell `PATH` or call `make`, `cmake`, or `ctest` directly.

### Build configuration and parallelism

Makefile builds compile independent translation units in parallel. The maximum parallel job count is `max(1, floor(detected logical CPU threads / 2) - 1)`; explicit `BUILD_JOBS` values are clamped to this ceiling. For example, a 16-thread host allows at most 7 jobs. Makefile derives `LOGICAL_CPUS` from host probes and does not accept an override that falsifies the detected count. Do not set `LOGICAL_CPUS` manually; tune parallelism with `BUILD_JOBS`.

Release builds default to `-O1 -DNDEBUG -pipe` to reduce compile time during development; `CMAKE_RELEASE_FLAGS` overrides the setting. The toolchain bootstrap installs ccache as a host-only compiler launcher. App and test targets share one build tree per launcher by default (`build-network`), so `hermit_core` is compiled once and reused when tests are built. Test executables and their shared `hermit_test_main` object are excluded from the default build and are built only by explicit test targets. ccache (GPL-3.0-or-later; see [the upstream license](https://ccache.dev/license.html)) can be reused across different build trees and is neither linked nor included in Hermit. Set `CMAKE_CXX_COMPILER_LAUNCHER=` to disable it or provide another compatible launcher explicitly.

### Incremental and clean build cadence

The launcher preserves the generated build tree when toolchain settings match and lets CMake recompile only affected sources after ordinary changes. For refactoring work, use repeated incremental builds in the same tree to measure affected translation units and iteration time; after several incremental checks, run a clean full build to validate the accumulated state. Choose cadence from change scope and recent measurements instead of repeating full builds after every edit.

`check-runtime-dispatch` compares command-mode references in the HTTP dispatch condition and handler blocks in both directions. The gate reads the delegated handler sources registered in `scripts/check_runtime_dispatch_coverage.cmake`. In the current scope, run it through `.\build.ps1 check-runtime-dispatch`; the POSIX equivalent is retained for possible future resumption. The check is syntactic and does not establish runtime reachability. Use the corresponding runtime regression tests as well.

All test executables share one compiled `hermit_test_main` object. The core tests are selected as three CTest modules: `hermit_test_core` for shared process/context/utility contracts, `hermit_test_core_cli` for CLI and INI configuration, and `hermit_test_core_runtime` for backend dispatch and runtime orchestration. `hermit_test_core` keeps its existing target and Google Test case names, while its tests are compiled from responsibility-focused translation units under `test/core/foundation_*.cpp`. Filters work the same while `test-affected` can build and run only the relevant group.

CLI configuration stream and scoped CLI/INI schema tests live in `test/core/config.cpp` and `test/core/cli*.cpp` under `hermit_test_core_cli`. Backend API and generation/output integration tests in `test/core/*_api.cpp`, `text_media.cpp`, and `runtime.cpp` use `hermit_test_core_runtime`. Shared process, context, cache, media, and utility contracts use focused `foundation_*.cpp` translation units under `hermit_test_core`; `test/test_core.cpp` remains the CMake module anchor for that target.

## Production area to test module

For changed repository-relative paths, `scripts/suggest-affected-tests.ps1 -Paths <path>,<path>` prints suggested Windows launcher commands. It does not execute them. Unknown paths, absolute paths, and parent-directory traversal recommend the full test suite. Header changes require a full run unless a build directory with complete, current GCC dependency records is supplied. Review the suggestions against the behavior changed, especially for shared code and loopback tests. Run the printed launcher commands with the permissions described above.

Add `-Quick` for preliminary feedback on mapped CLI and LLM production changes. This scoped run does not establish full coverage. Unknown paths still recommend full validation. Run the full suite before completing the change.

For header and C++ source changes, add `-BuildDirectory build-network` to include translation units found in existing GCC dependency files. A dependency of the shared production library, a header with no recorded dependents, missing dependency files, or other recorded project dependencies that are missing or newer than their dependency file recommends full validation. The requested source may be newer than its dependency file. Build the relevant targets first. Timestamp checks cannot detect all changes to include resolution, so the static mapping and behavior review still apply.

Production C++ source changes always recommend full validation. Compiler dependency files describe includes, while runtime consumers of the shared library may span other test modules.

| Changed area | Suggested targets | Notes |
| --- | --- | --- |
| `Hermit/cli/` | `hermit_test_core_cli` | Add `TEST_FILTER="ParseCommandLine.*"` for parser/configuration cases. |
| `Hermit/runtime_main.cpp`, `Hermit/log.cpp` | `hermit_test_core_cli` | CLI error status and log initialization fallback cases live in `test/core/cli.cpp`. |
| `Hermit/parser*` | `hermit_test_parser`; `hermit_test_core_runtime` for runtime macro behavior | Parser grammar and runtime expansion have separate coverage. |
| `Hermit/builtin*` | `hermit_test_builtin`; `hermit_test_core_runtime` for orchestration | Runtime target covers built-in use in generation/runtime flows. |
| `Hermit/filesystem*` | `hermit_test_filesystem`; `hermit_test_core` or `hermit_test_core_runtime` when used by a workflow | File helpers and end-to-end consumers are separate layers. |
| `Hermit/llm*` | `hermit_test_llm`, `hermit_test_llm_backend`; `hermit_test_core_cli` and `hermit_test_core_runtime` for CLI/dispatch mapping | Include API serialization and backend contract coverage when shared request handling changes. |
| `test/llm_backend/*.cpp` | `hermit_test_llm_backend` | Backend-specific translation units share the existing GTest suite and target. |
| ComfyUI files (`Hermit/cu*`) | `hermit_test_cu`; `hermit_test_core_runtime` for orchestration | Includes HTTP, upload, workflow and WebSocket contract cases. |
| Style-Bert-VITS2 files (`Hermit/sb*`) | `hermit_test_sb`; `hermit_test_llm_backend` for shared request handling | Shared request handling is covered separately from backend-specific behavior. |
| Stable Diffusion WebUI files (`Hermit/stable_diffusion*`) | `hermit_test_stable_diffusion_webui`; `hermit_test_core_cli` and `hermit_test_core_runtime` for command/dispatch mapping | — |
| TCP/HTTP/WebSocket transport (`Hermit/tcp*`, `Hermit/public_*`, `Hermit/platform/`) | `hermit_test_tcp`, `hermit_test_public_api`, plus affected backend module(s) | Platform or shared transport changes have broad reach; `hermit_test_public_api` includes a POSIX HTTPS authority case that is not executable in the current Windows scope. |
| Runtime/iteration (`Hermit/runtime_support.cpp`, `Hermit/iteration.cpp`) | `hermit_test_core`, `hermit_test_core_runtime`, `hermit_test_public_api`; relevant backend module(s) | Runtime support coverage is grouped with the affected core and backend modules. |

This mapping is a starting point, not a claim that modules are independent. For common types, configuration, transport, or broad runtime changes, run the launcher `test` target.

## Examples

Run only the LLM backend contract module:

```powershell
.\build.ps1 test-affected -TestTargets hermit_test_llm_backend
```

Run command-line parser cases from the core module:

```powershell
.\build.ps1 test-affected -TestTargets hermit_test_core_cli -TestFilter 'ParseCommandLine.*'
```

Run multiple affected modules and filter to a specific suite/case pattern:

```powershell
.\build.ps1 test-affected -TestTargets hermit_test_tcp,hermit_test_public_api -TestFilter '*Http*'
```

`TEST_FILTER` uses Google Test's `GTEST_FILTER` syntax. Unknown or unbounded impact should use the full Windows launcher `test` target. Project-local tools live under `.tools/msys64/`; every build/check/test command starts at the project launcher so a fresh shell uses the declared toolchain rather than inheriting an unrelated PATH selection.

生成結果収集・比較ツールの決定的な検査には `node --test tools/test_collect_evaluation.cjs tools/test_evaluate_results.cjs` を使います。合成 fixture と終了状態の例は [生成結果の比較と追跡](GENERATION_EVALUATION.md) を参照してください。この検査は backend へ接続しません。

履歴追跡の単体検査には `node --test tools/test_track_comfy_history.cjs` を使います。Windows の CLI を build 後、`HERMIT_TEST_EXECUTABLE` に実行ファイルを指定し、project-local runtime PATH を設定すると loopback 検査も実行します。実 backend への接続は行いません。

JSON 抽出の検査には `node --test tools/test_select_json.cjs` を使います。

共有モデルの一覧とハッシュ照合、リンク、破損時の動作は project-local Python で検査します。テストは一時ファイルを使用し、配布元や backend へ接続しません。

```powershell
& .\.tools\live-backends\python\cpython-3.12-local\python.exe .\scripts\test-live-model-cache.py
```

比較 CLI の実行ファイルを明示できる環境では `tools/test_cli_comparison.cjs` で同一の loopback 応答を比較できます。`HERMIT_TEST_EXECUTABLE`、`OLLAMA_TEST_EXECUTABLE`、`CURL_TEST_EXECUTABLE` に実行ファイルを指定します。未指定時はこの検査を skip します。モデルの起動や外部接続は不要です。
## KoboldCpp native stream の SDK 検証

`-Backend koboldcpp -DllKoboldNativeStream` は native SSE を DLL から取得し、配布 SDK の `checkStream` で検査します。各 message の token と finish_reason を検証し、終端欠落、error、終端後の追加イベントを拒否します。通常の OpenAI 互換 stream の `[DONE]` は要求しません。

LM Studio の生成 stream は旧 REST と OpenAI 互換経路で選択肢の index、終了理由、[DONE] の順序を検査します。専用 llmster の DLL 検証では callback 取消も実行します。

vLLM Whisper の SDK stream 検査は文字起こし・翻訳の chunk 型、ID、usage、終端を照合します。話者分離 JSON は delta・segment・done の構造と順序を回帰テストで確認します。専用 Whisper 実測は通常の文字起こし・翻訳と callback 取消を対象とします。

音声 multipart の SDK 検査は file/model の競合、field 名、timestamp 配列を確認します。KoboldCpp の音声形式と Ollama の transcript done 終端も検査します。Ollama の実測には `-ProbeOperations -DllOllamaAudio` を指定します。
## SDK schema の独立検証

`scripts/test-live-sdk-json-schema.ps1` は掲載例の入力・応答と境界値を Draft 2020-12 の独立実装で検査します。隔離 vLLM 環境の Python、`jsonschema`、WSL が必要です。通常の package test は Node.js の schema keyword 検査を実行します。構造検査は操作固有の意味や実 backend の動作を保証しません。

独立比較では公開入力・応答 schema の入れ子の制約も走査し、文字数・数値・配列長の境界と基本型を各 subschema で比較します。base64 の構文は schema の pattern で表し、SDK は大容量データを線形に検査します。

OpenAPI 台帳比較器の回帰は Python が検出された場合に CTest で実行します。保存した OpenAPI との比較は `scripts/check-openapi-inventory.py` を使用します。参照 parameter の解決と循環・欠落の拒否を検査します。 共通入力・body・ファイル入力への割当ては変換後の型も照合します。vLLM と Text Generation Web UI の選択した入力 schema は必須 field を照合し、Hermit の代替入力は対応表で確認します。実際の指定値と競合は SDK・DLL の境界テストで検証します。Style-Bert-VITS2 の voice query は SDK の型・enum・範囲と照合し、新規 field をレビュー対象として検出します。Stable Diffusion WebUI の一覧、vLLM と Text Generation Web UI の選択した応答では入れ子の field・型・必須指定と null 許容を照合します。取得済み schema の比較範囲は backend と対象 field により異なります。

比較可能な数値 field では `minimum`・`maximum` と排他的境界を合わせて評価します。同じ値でも SDK 側だけが境界値を除外する場合は制約の縮小として報告します。型や参照を解決できない場合は別途確認が必要です。

Stable Diffusion WebUI の SDK 契約を指定した場合、管理 action 10件の JSON 応答について上流の field と直接判定できる型を照合します。画像生成は画像 bytes を返すため、上流 JSON の全 field を SDK の返却契約には含めません。

ComfyUI の Python route 宣言は `scripts/check-comfy-source-inventory.py <source> docs/BACKEND_WEB_API_COVERAGE.md` で比較できます。隔離した ComfyUI source を指定します。動的な拡張、static mount、実行時の prefix・認証・応答は別途検証します。抽出器の回帰は CTest に含まれます。

Style-Bert-VITS2 の server と Editor の静的な route 宣言は `scripts/check-style-bert-source-inventory.py <source> docs/BACKEND_WEB_API_COVERAGE.md` で比較できます。Editor の `/api` prefix を含めて照合します。FastAPI が自動登録する文書 route と実行時の応答は別途確認します。抽出器の回帰は CTest に含まれます。

`--sdk-index library/contracts/index.json` を指定すると Editor の入力モデルの field、型、必須指定とネストした合成入力も上流 source と照合します。上流の実行やモデルの読み込みは不要です。

同じ検査で音素、モデル一覧、辞書の応答 field と必須指定も照合します。Python の型注釈を比較する静的検査であり、実際の JSON 応答は別途 DLL プローブで確認します。

SDK package test は掲載例から操作固有の必須入力と JSON body の必須 field を一つずつ除き、SDK validator と公開 DLL の拒否を照合します。HTTP が送信されないことも確認します。ファイル入力の解決が必要な例はこの検査から除きます。

TextGen の静的な route 宣言は `scripts/check-textgen-source-inventory.py <modules/api> docs/BACKEND_WEB_API_COVERAGE.md` で比較できます。動的な登録と実行時の応答は別途確認します。抽出器の回帰は CTest に含まれます。

Ollama の Gin route 宣言は `scripts/check-ollama-source-inventory.py <routes.go> docs/BACKEND_WEB_API_COVERAGE.md` で比較できます。隔離した upstream source を指定します。抽出器の回帰は CTest に含まれます。実行時の認証・応答は別途検証します。

vLLM の Responses 取得ストリームでは、`starting_after` 指定時に各イベントの sequence number が再開位置を超えることを SDK で検査します。欠落・境界値の再送と `body_json` 経由の指定を SDK 契約検査で確認します。
