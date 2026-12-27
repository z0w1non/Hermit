# Dependencies and licenses

Windows 配布 smoke は同梱する DLL を MSYS2 の package metadata と照合します。`scripts/inspect-windows-runtime-notices.ps1 -DllNames <dll-name>` は package、版、license、notice file 数を報告します。metadata が見つからない DLL は隔離 smoke を失敗させ、notice が不足する場合は要確認として表示します。notice の存在は再配布条件の充足を保証しません。実際の配布前に各 notice の内容と GCC runtime exception の条件を確認してください。`-SelfTest` で metadata parser を検証できます。

Windows package test は install 済み CLI・SDK と C consumer の PE 依存をまとめて調べ、隔離環境で SDK のロードを確認します。製品 DLL 自体は MSYS2 package metadata の対象外です。

Hermit's own source is distributed under the MIT License; the canonical license text and copyright notice are in the repository root [`LICENSE`](../LICENSE). This project license does not replace or change the licenses of bundled, linked, or build-time components listed below. Preserve each component's required notices when redistributing it.

POSIX-only license note: the retained Linux/macOS adapters use external libcurl. Linux/macOS environment setup and runtime verification are indefinitely deferred under [`ISS-040`](ISSUES.md#未解決課題). Their selected TLS backend and transitive runtime notices must be reviewed if that work resumes or those binaries are packaged. This is separate from the current Windows x64 dependency set.

## Windows x64 license audit (2026-12-13; package snapshot 2026-12-11)

The root project license, CMake link configuration, toolchain bootstrap package definitions, current `third_party/` contents, recorded Windows toolchain package versions, and notice bundle were reviewed. `third_party/` contains nlohmann JSON 3.12.0; Boost is supplied by the project-local MSYS2 package, recorded as 1.92.0-4. POSIX dependencies are supplied by the platform package manager. The Windows package snapshot recorded on 2026-12-11 lists Make 4.4.1-3, CMake 4.5.1-1, GCC 16.2.0-7, ccache 4.14.3-2, and Google Test 1.18.0-1. MSYS2 package metadata keeps their existing license identifiers: GPL3 for Make, MIT for CMake, GCC's GPL license with compiler/runtime exceptions, GPL-3.0-or-later for ccache, and BSD-3-Clause for Google Test. Boost and nlohmann notices are in [`../THIRD_PARTY_NOTICES.md`](../THIRD_PARTY_NOTICES.md); the root [`LICENSE`](../LICENSE) remains Hermit's separate MIT license. This audit does not inspect or claim compliance for a binary release package.

| Scope | Finding | Status |
| --- | --- | --- |
| Hermit source | The root `LICENSE` contains the project MIT license and notice. | Confirmed; unchanged |
| Boost | Headers and linked libraries are supplied by the selected toolchain package; no Boost source is vendored. The Windows MSYS2 snapshot records Boost 1.92.0-4. Its components use Boost Software License 1.0; preserve the package notices if redistributing them. | License and notice requirement recorded; no release package produced |
| nlohmann JSON | Vendored `json.hpp` declares version 3.12.0. Its SPDX blocks include MIT, CC0-1.0, and an Abseil-derived `MIT AND Apache-2.0` portion; these attributions and Apache license text are in the notice bundle. | License identifiers inspected; notices present |
| libcurl | Retained POSIX builds link external libcurl. Its `curl` license, package-specific copyright/permission notice, and any TLS backend notices are recorded as release requirements in `THIRD_PARTY_NOTICES.md`; POSIX is currently indefinitely deferred. | No Windows link; no POSIX runtime package built for this audit |
| WinHTTP and Windows system libraries | CMake links Windows-provided system libraries; no vendored copies appear in the project configuration. | System-provided |
| Build and test tools | Google Test is linked only to test targets. CMake, Make, compiler, and bootstrap packages run as separate tools. | Outside application runtime notices |

**Release packaging:** the CMake SDK install places the project license, third-party notices and `LICENSES` under `${CMAKE_INSTALL_DATADIR}/licenses/Hermit`. There is no automated binary release packaging or upload workflow. Before binary redistribution, inspect the resolved runtime dependencies and TLS backend and include all notices required for the libraries actually shipped, following `THIRD_PARTY_NOTICES.md`. This does not change Hermit's MIT license.

## Components linked or included by the application

| Component | Use | License | Source |
| --- | --- | --- | --- |
| Boost (`program_options`, `url`, `nowide`, `log`, `filesystem`, and headers; supplied by the selected toolchain package) | CLI parsing, URL handling, streams and runtime utilities | Boost Software License 1.0 | [License text](https://www.boost.org/LICENSE_1_0.txt) |
| libcurl (Linux/macOS HTTPS and WebSocket adapters; minimum 7.86) | HTTPS/WSS requests without automatic redirect following, response streaming, and system proxy/certificate integration | curl license (`curl`, MIT/X derivative); preserve curl's copyright and permission notice. The selected TLS backend may add separate license and notice obligations. | [Official license](https://curl.se/docs/copyright.html) |
| nlohmann JSON 3.12.0 (vendored under `third_party/`) | JSON parsing and serialization | MIT with embedded portions identified as CC0-1.0 and MIT AND Apache-2.0; all applicable notice texts/attributions are retained in `THIRD_PARTY_NOTICES.md` and `LICENSES/Apache-2.0.txt`. | [Upstream project](https://github.com/nlohmann/json) |
| WinHTTP | Windows HTTPS and WebSocket (`ws://` / `wss://`) adapters | Windows system component; supplied by the target OS/toolchain | [Microsoft WinHTTP](https://learn.microsoft.com/windows/win32/winhttp/about-winhttp) |

The dependency licenses do not change Hermit's MIT license. Keep upstream notices when redistributing dependencies, using `THIRD_PARTY_NOTICES.md` as the central guide.

## Build-only tools and test dependencies

| Tool/component | Use | License reference | Distribution note |
| --- | --- | --- | --- |
| MSYS2 bootstrap environment | Downloads pinned build environment under `.tools/msys64/` | [MSYS2 project](https://www.msys2.org/) and individual package metadata | Local build environment only; do not include it in application packages |
| GNU Make 4.4.1-3 | Build orchestration | GPL3; [MSYS2 package metadata](https://packages.msys2.org/packages/make?repo=msys&variant=x86_64) | Executed as a separate build process; not linked into Hermit |
| GCC 16.2.0-7 (Windows); distro `g++` (Debian/Ubuntu, version not pinned) | C++ compiler | Windows package metadata: GPL-3.0-or-later WITH GCC-exception-3.1 AND GFDL-1.3-or-later; [MSYS2 package metadata](https://packages.msys2.org/packages/mingw-w64-ucrt-x86_64-gcc). POSIX package licensing and file-specific exceptions must be checked in the selected distribution's source-package metadata; see [Debian GCC copyright](https://sources.debian.org/src/gcc-14/14.4.0-4/debian/copyright) and the [GCC Runtime Library Exception FAQ](https://www.gnu.org/licenses/gcc-exception-3.1-faq.html). | Windows compiler is a separate build process. POSIX compiler version and notices are unaudited while ISS-040 is deferred |
| LLVM/Clang (macOS Homebrew; deferred POSIX bootstrap) | C++ compiler | Apache-2.0 WITH LLVM-exception; [LLVM license policy](https://llvm.org/docs/DeveloperPolicy.html) | Not part of the current Windows build; executed as a separate process if POSIX work resumes |
| GCC runtime libraries | Support compiled C++ programs | GCC Runtime Library Exception and related licenses; see [MSYS2 package metadata](https://packages.msys2.org/packages/mingw-w64-ucrt-x86_64-gcc-libs) | Runtime distribution is a separate compliance decision; bootstrap does not copy runtime DLLs into application output |
| CMake 4.5.1-1 | Configure and generate builds | MIT; [MSYS2 package metadata](https://packages.msys2.org/packages/mingw-w64-ucrt-x86_64-cmake) | Installed into project-local MSYS2; not linked into Hermit |
| ccache 4.14.3-2 | Optional compiler cache | GPL-3.0-or-later; [upstream license](https://ccache.dev/license.html) | Host build tool; neither linked nor included in Hermit |
| Google Test and Google Mock 1.18.0-1 | Test executables; required to configure the shared build tree | BSD-3-Clause; [MSYS2 package metadata](https://packages.msys2.org/packages/mingw-w64-ucrt-x86_64-gtest) | Build/test-only dependency; not part of the application target |

On Windows x64, `.\build.ps1` downloads the versioned MSYS2 base archive into ignored `.tools/downloads/`, verifies its pinned SHA-256 digest, extracts to ignored `.tools/msys64/`, and installs Make, CMake, GCC, Boost, ccache, and Google Test using `pacman` with package-signature checking enabled. Google Test is a test dependency required to configure the shared CMake tree. Each launcher invocation checks whether the full required package set is installed. It runs `pacman -Syu` twice and installs required packages only when at least one required package is missing; with the full package set present, it records installed versions without updating. A failed package query aborts bootstrap rather than being treated as a missing-package result. The official MSYS2 geo-redirect mirror is preferred over its primary server, with signed repository mirrors retained as fallbacks. The launcher selects project-local executable paths when configuring and building. The installed package versions are recorded in ignored `build-toolchain/packages.txt`. POSIX scripts still describe Debian/Ubuntu apt and macOS Homebrew dependencies, but environment setup and execution are indefinitely deferred. These tools run as separate build processes and the bootstrap never places them into the application output. The POSIX libcurl TLS backend remains outside the current Windows audit.

The installer release is pinned, while pacman package versions follow the signed MSYS2 repositories at build time; this provides verified downloads but not a bit-for-bit reproducible toolchain. The installer is downloaded from the official MSYS2 GitHub release and checked against the release SHA-256 digest recorded in `bootstrap-toolchain.ps1`. For higher-assurance or offline builds, verify the installer signature against the fingerprint published by the [official MSYS2 installer guide](https://www.msys2.org/docs/installer/) and maintain an approved package snapshot internally.

Build Windows x64 with `.\build.ps1 build`; run all tests with `.\build.ps1 test`, or select affected targets with `.\build.ps1 test-affected -TestTargets hermit_test_core -TestFilter 'ParseCommandLine.*'`. CMake 3.20 or newer is required. The Windows bootstrap supports x64 with MinGW-w64 GCC. `.github/workflows/windows-build.yml` builds the application, runs all tests, and records toolchain package versions and linked runtime DLLs. The POSIX workflow and `bash ./bootstrap-posix-toolchain.sh verify` are retained but execution is indefinitely deferred under ISS-040. Current license review covers the Windows build/toolchain and source notices, not a binary release package; inspect the exact linked runtime DLLs and preserve their notices before redistribution. Any compiler, linked runtime, or packaging change requires a fresh license review.



