# Selective test execution

**Toolchain rule:** Every operation that starts Make, CMake, CTest, or a compiler—including checks, profiling, and diagnostics—must start through the project launcher (`<launcher> <target>`), including after opening a new shell or resuming work. Do not run `toolchain-info` as a preflight at the start or resumption of a work session: each launcher invocation prepares and selects its toolchain. Run `toolchain-info` only after installing/updating the toolchain or when diagnosing its selected paths and versions. If a launcher fails, record its exit code and reason; do not fall back to host-PATH tools. Add a launcher target/parameter when a diagnostic needs an invocation it does not expose. Historical raw `make` commands in `docs/ISSUES.md` are records, not current instructions.

Project-level permanent command approvals are listed in [`APPROVED_COMMANDS.md`](APPROVED_COMMANDS.md), with an exact prefix and bounded scope. A one-time approval is not added to that list. The user has authorized loopback tests in this workspace; apply that authorization when preparing the initial operation and do not ask again.

Before a test or standalone CLI smoke, select its exact targets and operation, identify whether it uses loopback or project-local runtime files, and prepare the invocation with all required permissions. For a Windows launcher, start the first invocation with `require_escalated` and include MSYS2 startup plus generated-directory writes under the project workdir. If the selected test or smoke uses loopback, include `127.0.0.1` bind/connect access in that same initial invocation and its justification. For a standalone Windows CLI smoke, include required project-local runtime/file access at startup as well. Do not run a permission-limited probe first or start unless the initial invocation can carry every required permission. The operation itself must start once with the complete permission set; it must never reach the state where the same smoke is rerun after adding loopback permission.

When launching a Windows executable from the build directory, include the project-local `.tools/msys64/ucrt64/bin` and `.tools/msys64/usr/bin` directories in that process's `PATH` so the GCC runtime DLLs resolve. `build.ps1` configures this path for build/test child processes; a separate CLI process does not inherit it. Runtime DLLs are not copied into the application output. This local smoke setup is not a packaging recipe; distribution requires the license review in [`DEPENDENCIES.md`](DEPENDENCIES.md).

If the initial permission request is rejected, or the operation reports a permission failure, stop and report it; do not rerun or schedule the same operation with changed permissions. Keep listeners and clients on `127.0.0.1`. If automatic approval review rejects the initial request, stop without changing execution paths. The project command list does not bypass platform controls; automatic review is not human authorization. Record task-relevant impact and confirmed evidence in `ISSUES.md` or the specialist document.

If MSYS2 `bash.exe` fails before its command runs with `NtCreateDirectoryObject(\BaseNamedObjects\msys-2.0S...) ... 0xC0000022`, treat it as process/container access denial while MSYS2 initializes its Windows object namespace. It is not evidence of a missing package or a pacman/mirror failure: do not start `pacman -Syu`, change filesystem ACLs, or switch to host tools to address this signature. Include MSYS2 startup and project-workdir permissions from the first invocation of each independently selected launcher operation. A permission failure does not authorize repeating the failed operation; stop and report it.

For toolchain installation/update or path/version diagnosis, run:

```powershell
./build.ps1 toolchain-info
```

```sh
bash ./bootstrap-posix-toolchain.sh toolchain-info
```

Hermit keeps test files in separate Google Test executables so a local change can rerun only relevant modules. The build target and CTest name are `hermit_test_<module>`, derived from `test_<module>.cpp`. Use `./build.ps1 test` on Windows or `bash ./bootstrap-posix-toolchain.sh test` on POSIX to build and run every module; use the corresponding `test-affected` launcher target to build and run only named modules.

Loopback runtime tests connect only to `127.0.0.1`; do not redirect them to an external service or network host.

Each launcher invocation prepares/validates its toolchain and selects Make, CMake, compiler, and test runner; Windows tools are selected from the repository's `.tools/msys64/`, while POSIX tools are installed by apt/Homebrew and selected by absolute path. On Windows, `pacman -Syu` runs only after `pacman -Q` reports one or more required packages missing. A bash/pacman startup or query error aborts bootstrap instead of being treated as a missing package. Do not rely on a previously initialized shell PATH or call `make`, `cmake`, or `ctest` directly: those can select unrelated host tools. Makefile builds compile independent translation units in parallel. The maximum parallel job count is `max(1, floor(detected logical CPU threads / 2) - 1)`; explicit `BUILD_JOBS` values are clamped to this ceiling. For example, a 16-thread host allows at most 7 jobs. Release builds default to `-O1 -DNDEBUG -pipe` to reduce compile time during development; `CMAKE_RELEASE_FLAGS` overrides the setting. The toolchain bootstrap installs ccache as a host-only compiler launcher. App and test targets share one build tree per launcher by default (`build-network` on Windows, `build-posix` on POSIX), so `hermit_core` is compiled once and reused when tests are built. Test executables and their shared `hermit_test_main` object are excluded from the default build and are built only by explicit test targets. ccache (GPL-3.0-or-later; see [the upstream license](https://ccache.dev/license.html)) remains useful across different build trees and is neither linked nor included in Hermit. Set `CMAKE_CXX_COMPILER_LAUNCHER=` to disable it or provide another compatible launcher explicitly. The launcher preserves the generated build tree when toolchain settings match and lets CMake recompile only affected sources after ordinary changes. For refactoring work, use repeated incremental builds in the same tree to measure affected translation units and iteration time; after several incremental checks, run a clean full build to validate the accumulated state. Choose cadence from change scope and recent measurements instead of repeating full builds after every edit.

Makefile derives `LOGICAL_CPUS` from the host probes and does not accept an override that falsifies the detected count. Do not set `LOGICAL_CPUS` manually; tune parallelism with `BUILD_JOBS`, which remains clamped to `max(1, floor(LOGICAL_CPUS / 2) - 1)`.

`check-runtime-dispatch` compares HTTP handler command modes in `ExceptionSafeMain` and delegated runtime dispatch translation units with the modes admitted by its HTTP dispatch condition. The gate reads the delegated handler sources registered in `scripts/check_runtime_dispatch_coverage.cmake`. Run it through `./build.ps1 check-runtime-dispatch` on Windows or `bash ./bootstrap-posix-toolchain.sh check-runtime-dispatch` on POSIX. This prevents a handler from silently becoming unreachable when a new command mode is added.

All test executables share one compiled `hermit_test_main` object. The core tests are selected as three CTest modules: `hermit_test_core` for shared process/context/utility contracts, `hermit_test_core_cli` for CLI and INI configuration, and `hermit_test_core_runtime` for backend dispatch and runtime orchestration. They remain in one Google Test namespace and keep their existing case names, so filters work the same while `test-affected` can build and run only the relevant group.

CLI configuration stream and scoped CLI/INI schema tests live in `test/core/config.cpp` and `test/core/cli*.cpp` under `hermit_test_core_cli`. Backend API and generation/output integration tests in `test/core/*_api.cpp`, `text_media.cpp`, and `runtime.cpp` use `hermit_test_core_runtime`. The smaller `test/test_core.cpp` contains shared process, context, media, and utility contracts in `hermit_test_core`.

## Production area to test module

| Changed area | Suggested targets | Notes |
| --- | --- | --- |
| `Hermit/cli/` | `hermit_test_core_cli` | Add `TEST_FILTER="ParseCommandLine.*"` for parser/configuration cases. |
| `Hermit/parser*` | `hermit_test_parser`; `hermit_test_core_runtime` for runtime macro behavior | Parser grammar and runtime expansion have separate coverage. |
| `Hermit/builtin*` | `hermit_test_builtin`; `hermit_test_core_runtime` for orchestration | Runtime target covers built-in use in generation/runtime flows. |
| `Hermit/filesystem*` | `hermit_test_filesystem`; `hermit_test_core` or `hermit_test_core_runtime` when used by a workflow | File helpers and end-to-end consumers are separate layers. |
| `Hermit/llm*` | `hermit_test_llm`, `hermit_test_llm_backend`; `hermit_test_core_cli` and `hermit_test_core_runtime` for CLI/dispatch mapping | Include API serialization and backend contract coverage when shared request handling changes. |
| ComfyUI files (`Hermit/cu*`, `Hermit/comfyui.cpp`) | `hermit_test_cu`; `hermit_test_core_runtime` for orchestration | Includes HTTP, upload, workflow and WebSocket contract cases. |
| Style-Bert-VITS2 files (`Hermit/sb*`, `Hermit/style-bert-vits2.cpp`) | `hermit_test_sb`; `hermit_test_llm_backend` for shared request handling |  |
| Stable Diffusion WebUI files (`Hermit/stable_diffusion*`) | `hermit_test_stable_diffusion_webui`; `hermit_test_core_cli` and `hermit_test_core_runtime` for command/dispatch mapping |  |
| TCP/HTTP/WebSocket transport (`Hermit/tcp*`, `Hermit/public_*`, `Hermit/platform/`) | `hermit_test_tcp`, `hermit_test_public_api`, plus affected backend module(s) | Platform or shared transport changes have broad reach; `hermit_test_public_api` includes POSIX HTTPS authority validation. |
| Runtime/process/iteration (`Hermit/process.cpp`, `Hermit/iteration.cpp`, `Hermit/platform/*/process_control.cpp`) | `hermit_test_core`, `hermit_test_core_runtime`, `hermit_test_public_api`; relevant backend module(s) | `hermit_test_public_api` covers the no-match process enumeration result; shared orchestration changes may affect multiple backends. |

This mapping is a starting point, not a claim that modules are independent. For common types, configuration, transport, or broad runtime changes, run the launcher `test` target.

## Examples

Run only the LLM backend contract module (POSIX example; use `./build.ps1 test-affected -TestTargets hermit_test_llm_backend` on Windows):

```sh
TEST_TARGETS="hermit_test_llm_backend" bash ./bootstrap-posix-toolchain.sh test-affected
```

Run command-line parser cases from the core module:

```sh
TEST_TARGETS="hermit_test_core_cli" TEST_FILTER="ParseCommandLine.*" bash ./bootstrap-posix-toolchain.sh test-affected
```

Run multiple affected modules and filter to a specific suite/case pattern:

```sh
TEST_TARGETS="hermit_test_tcp hermit_test_public_api" TEST_FILTER="*Http*" bash ./bootstrap-posix-toolchain.sh test-affected
```

`TEST_FILTER` uses Google Test's `GTEST_FILTER` syntax. Unknown or unbounded impact should use the full launcher `test` target. On Windows, project-local tools live under `.tools/msys64/`. On POSIX, bootstrap resolves tools installed by apt/Homebrew and invokes them by absolute path; it does not copy those packages into the repository. In either case, every build/check/test command should start at the project launcher so a fresh shell uses the declared toolchain rather than inheriting an unrelated PATH selection.
