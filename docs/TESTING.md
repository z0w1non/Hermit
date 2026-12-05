# Selective test execution

**Toolchain rule:** At the start of each work session, run `./build.ps1 toolchain-info` on Windows or `bash ./bootstrap-posix-toolchain.sh toolchain-info` on POSIX to inspect the selected tool paths and versions. Every subsequent operation that starts Make, CMake, CTest, or a compiler—including checks, profiling, and diagnostics—must also start through that project's launcher (`<launcher> <target>`), including after opening a new shell or resuming work. If the launcher fails, record its exit code and reason; do not fall back to host-PATH tools. Add a launcher target/parameter when a diagnostic needs an invocation it does not expose. Historical raw `make` commands in `docs/ISSUES.md` are records, not current instructions.

Project-level permanent command approvals are listed in [`APPROVED_COMMANDS.md`](APPROVED_COMMANDS.md), with an exact prefix and bounded scope. A one-time approval is not added to that list. If sandbox, permission, workdir, OS, or toolchain startup blocks a command, stop that attempt; do not automatically retry with escalation or substitute another execution path. Record task-relevant impact and confirmed evidence in `ISSUES.md` or the specialist document. The project list does not bypass platform sandbox or approval controls; use the available approval mechanism when it requires a separate platform authorization, and do not treat automatic review as human authorization.

```powershell
./build.ps1 toolchain-info
```

```sh
bash ./bootstrap-posix-toolchain.sh toolchain-info
```

Hermit keeps test files in separate Google Test executables so a local change can rerun only relevant modules. The build target and CTest name are `hermit_test_<module>`, derived from `test_<module>.cpp`. Use `./build.ps1 test` on Windows or `bash ./bootstrap-posix-toolchain.sh test` on POSIX to build and run every module; use the corresponding `test-affected` launcher target to build and run only named modules.

Each launcher invocation prepares/validates its toolchain and selects Make, CMake, compiler, and test runner; Windows tools are selected from the repository's `.tools/msys64/`, while POSIX tools are installed by apt/Homebrew and selected by absolute path. Do not rely on a previously initialized shell PATH or call `make`, `cmake`, or `ctest` directly: those can select unrelated host tools. Makefile builds compile independent translation units in parallel. The `BUILD_JOBS` default is at most one fewer than the detected logical CPU count (`nproc`, `getconf`, macOS `sysctl`, or Windows `NUMBER_OF_PROCESSORS`), with a minimum of one job; explicit `BUILD_JOBS` values are clamped to the same ceiling. For example, on a 16-logical-CPU host, set `BUILD_JOBS=16` and run the launcher `build` target to use at most 15 jobs. Release builds default to `-O1 -DNDEBUG -pipe` to reduce compile time during development; `CMAKE_RELEASE_FLAGS` overrides the setting. The toolchain bootstrap installs ccache as a host-only compiler launcher. App and test targets share one build tree per launcher by default (`build-network` on Windows, `build-posix` on POSIX), so `hermit_core` is compiled once and reused when tests are built. Test executables and their shared `hermit_test_main` object are excluded from the default build and are built only by explicit test targets. ccache (GPL-3.0-or-later; see [the upstream license](https://ccache.dev/license.html)) remains useful across different build trees and is neither linked nor included in Hermit. Set `CMAKE_CXX_COMPILER_LAUNCHER=` to disable it or provide another compatible launcher explicitly. The launcher preserves the generated build tree when toolchain settings match and lets CMake recompile only affected sources after ordinary changes.

All test executables share one compiled `hermit_test_main` object. Their test source files remain separate translation units and executables, so affected modules can still be built independently.

## Production area to test module

| Changed area | Suggested targets | Notes |
| --- | --- | --- |
| `Hermit/cli/` | `hermit_test_core` | Add `TEST_FILTER="ParseCommandLine.*"` for parser/configuration cases. |
| `Hermit/parser*` | `hermit_test_parser`; `hermit_test_core` for runtime macro behavior | Parser grammar and runtime expansion have separate coverage. |
| `Hermit/builtin*` | `hermit_test_builtin`; `hermit_test_core` for orchestration | The core target covers built-in use in generation/runtime flows. |
| `Hermit/filesystem*` | `hermit_test_filesystem`; `hermit_test_core` when used by a workflow | File helpers and end-to-end consumers are separate layers. |
| `Hermit/llm*` | `hermit_test_llm`, `hermit_test_llm_backend`; `hermit_test_core` for command/runtime mapping | Include both API serialization and backend contract coverage when shared request handling changes. |
| ComfyUI files (`Hermit/cu*`, `Hermit/comfyui.cpp`) | `hermit_test_cu`; `hermit_test_core` for orchestration | Includes HTTP, upload, workflow and WebSocket contract cases. |
| Style-Bert-VITS2 files (`Hermit/sb*`, `Hermit/style-bert-vits2.cpp`) | `hermit_test_sb`; `hermit_test_llm_backend` for shared request handling |  |
| Stable Diffusion WebUI files (`Hermit/stable_diffusion*`) | `hermit_test_stable_diffusion_webui`; `hermit_test_core` for command/runtime mapping |  |
| TCP/HTTP/WebSocket transport (`Hermit/tcp*`, `Hermit/public_*`, `Hermit/platform/`) | `hermit_test_tcp`, `hermit_test_public_api`, plus affected backend module(s) | Platform or shared transport changes have broad reach; `hermit_test_public_api` includes POSIX HTTPS authority validation. |
| Runtime/process/iteration (`Hermit/process.cpp`, `Hermit/iteration.cpp`, `Hermit/platform/*/process_control.cpp`) | `hermit_test_core`, `hermit_test_public_api`; relevant backend module(s) | `hermit_test_public_api` covers the no-match process enumeration result; shared orchestration changes may affect multiple backends. |

This mapping is a starting point, not a claim that modules are independent. For common types, configuration, transport, or broad runtime changes, run the launcher `test` target.

## Examples

Run only the LLM backend contract module (POSIX example; use `./build.ps1 test-affected -TestTargets hermit_test_llm_backend` on Windows):

```sh
TEST_TARGETS="hermit_test_llm_backend" bash ./bootstrap-posix-toolchain.sh test-affected
```

Run command-line parser cases from the core module:

```sh
TEST_TARGETS="hermit_test_core" TEST_FILTER="ParseCommandLine.*" bash ./bootstrap-posix-toolchain.sh test-affected
```

Run multiple affected modules and filter to a specific suite/case pattern:

```sh
TEST_TARGETS="hermit_test_tcp hermit_test_public_api" TEST_FILTER="*Http*" bash ./bootstrap-posix-toolchain.sh test-affected
```

`TEST_FILTER` uses Google Test's `GTEST_FILTER` syntax. Unknown or unbounded impact should use the full launcher `test` target. On Windows, project-local tools live under `.tools/msys64/`. On POSIX, bootstrap resolves tools installed by apt/Homebrew and invokes them by absolute path; it does not copy those packages into the repository. In either case, every build/check/test command should start at the project launcher so a fresh shell uses the declared toolchain rather than inheriting an unrelated PATH selection.
