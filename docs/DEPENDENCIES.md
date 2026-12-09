# Dependencies and licenses

Hermit's own source is distributed under the MIT License; the canonical license text and copyright notice are in the repository root [`LICENSE`](../LICENSE). This project license does not replace or change the licenses of bundled, linked, or build-time components listed below. Preserve each component's required notices when redistributing it.

On macOS, the POSIX bootstrap selects Homebrew's `curl` formula through `CURL_ROOT` because Homebrew marks curl keg-only while macOS provides a system curl. The POSIX CI workflow verifies that the built executable links to the Homebrew formula. The transitive runtime dependencies and selected TLS backend still require license review before packaging.

## Notification audit status

The current source tree and dependency configuration were audited, and the notices for vendored components are collected in [`../THIRD_PARTY_NOTICES.md`](../THIRD_PARTY_NOTICES.md). Hermit's own MIT license remains the separate root [`LICENSE`](../LICENSE). This audit covers repository contents and configured dependency categories; it does not claim that an unpublished binary package was inspected.

| Scope | Finding | Status |
| --- | --- | --- |
| Hermit source | The root `LICENSE` contains the project MIT license and notice. | Confirmed; unchanged |
| Boost source | Vendored headers and sources declare Boost Software License 1.0; its full text and preservation requirement are in `THIRD_PARTY_NOTICES.md`. The exact version of the partial vendored snapshot is not recorded. | Notice present; version metadata unavailable |
| Boost binaries | CMake links Boost libraries; the local vcpkg install contains Boost 1.91.0, while the normal bootstrap uses platform toolchain packages. | License and notice requirement recorded; no release package produced |
| nlohmann JSON | Vendored `json.hpp` declares version 3.12.0. Its SPDX blocks include MIT, CC0-1.0, and an Abseil-derived `MIT AND Apache-2.0` portion; these attributions and Apache license text are in the notice bundle. | License identifiers inspected; notices present |
| libcurl | POSIX builds link external libcurl. Its `curl` license, package-specific copyright/permission notice, and any TLS backend notices are recorded as release requirements in `THIRD_PARTY_NOTICES.md`. | Requirement recorded; no POSIX runtime package built for this audit |
| WinHTTP and Windows system libraries | CMake links Windows-provided system libraries; no vendored copies appear in the project configuration. | System-provided |
| Build and test tools | Google Test is linked only to test targets. CMake, Make, compiler, and bootstrap packages run as separate tools. | Outside application runtime notices |
| `vcpkg_installed/` | The generated directory contains additional packages, but is not a release payload and inspected CMake caches do not select a vcpkg toolchain. `vcpkg.json` identifies Boost, non-Windows curl, and the optional test feature. | Local dependency evidence; not presumed shipped |

**Release packaging:** this repository has build/test workflows but no binary packaging or upload workflow. Before any future binary redistribution, inspect its resolved runtime dependencies and TLS backend and include all notices required for the libraries actually shipped, following `THIRD_PARTY_NOTICES.md`. This does not change Hermit's MIT license.

## Components linked or included by the application

| Component | Use | License | Source |
| --- | --- | --- | --- |
| Boost (`program_options`, `url`, `nowide`, `stacktrace`, `log`, `process`, `filesystem`, plus included Boost headers) | CLI parsing, URL handling, streams and runtime utilities | Boost Software License 1.0 | [License text](https://www.boost.org/LICENSE_1_0.txt) |
| libcurl (Linux/macOS HTTPS and WebSocket adapters; minimum 7.86) | HTTPS/WSS requests, redirects, response streaming, and system proxy/certificate integration | curl license (`curl`, MIT/X derivative); preserve curl's copyright and permission notice. The selected TLS backend may add separate license and notice obligations. | [Official license](https://curl.se/docs/copyright.html) |
| nlohmann JSON 3.12.0 (vendored under `third_party/`) | JSON parsing and serialization | MIT with embedded portions identified as CC0-1.0 and MIT AND Apache-2.0; all applicable notice texts/attributions are retained in `THIRD_PARTY_NOTICES.md` and `LICENSES/Apache-2.0.txt`. | [Upstream project](https://github.com/nlohmann/json) |
| WinHTTP | Windows HTTPS and WebSocket (`ws://` / `wss://`) adapters | Windows system component; supplied by the target OS/toolchain | [Microsoft WinHTTP](https://learn.microsoft.com/windows/win32/winhttp/about-winhttp) |

The dependency licenses do not change Hermit's MIT license. Keep upstream notices when redistributing dependencies, using `THIRD_PARTY_NOTICES.md` as the central guide.

## Build-only tools and test dependencies

| Tool/component | Use | License reference | Distribution note |
| --- | --- | --- | --- |
| MSYS2 bootstrap environment | Downloads pinned build environment under `.tools/msys64/` | [MSYS2 project](https://www.msys2.org/) and individual package metadata | Local build environment only; do not include it in application packages |
| GNU Make | Build orchestration | [GPLv3 or later](https://www.gnu.org/software/make/) | Executed as a separate build process; not linked into Hermit |
| GCC | C++ compiler | GPL-3.0-or-later WITH GCC-exception-3.1 AND GFDL-1.3-or-later; [MSYS2 package metadata](https://packages.msys2.org/packages/mingw-w64-ucrt-x86_64-gcc) | Executed as a separate build process; not linked into Hermit |
| LLVM/Clang (macOS bootstrap) | C++ compiler | Apache-2.0 WITH LLVM-exception; [LLVM license policy](https://llvm.org/docs/DeveloperPolicy.html) | Executed as a separate build process; not linked into Hermit |
| GCC runtime libraries | Support compiled C++ programs | GCC Runtime Library Exception and related licenses; see [MSYS2 package metadata](https://packages.msys2.org/packages/mingw-w64-ucrt-x86_64-gcc-libs) | Runtime distribution is a separate compliance decision; bootstrap does not copy runtime DLLs into application output |
| CMake | Configure and generate builds | MIT for the current MSYS2 package ([package metadata](https://packages.msys2.org/packages/mingw-w64-ucrt-x86_64-cmake)); platform package license metadata applies elsewhere | Installed into the project-local MSYS2 environment on Windows and through apt/Homebrew on POSIX; not linked into Hermit |
| Google Test and Google Mock | Test executables; required to configure the shared build tree | [BSD 3-Clause](https://github.com/google/googletest/blob/main/LICENSE) | Build-only dependency; not part of the application target |

On Windows x64, `./build.ps1` downloads the versioned MSYS2 base archive into ignored `.tools/downloads/`, verifies its pinned SHA-256 digest, extracts to ignored `.tools/msys64/`, and installs Make/CMake/GCC/Boost/Google Test using `pacman` with package-signature checking enabled. Each launcher invocation checks whether the full required package set is installed. It runs `pacman -Syu` twice and installs the required packages only when at least one required package is missing; with the full package set present, it records the installed versions without running a system update. A failed package query aborts bootstrap rather than being treated as a missing-package result. The official MSYS2 geo-redirect mirror is preferred over its primary server, with signed repository mirrors retained as fallbacks. The launcher selects project-local executable paths when configuring and building. The installed package versions are recorded in ignored `build-toolchain/packages.txt`. On Debian/Ubuntu Linux, `bash ./bootstrap-posix-toolchain.sh` obtains Make/GCC, CMake, Boost, and libcurl through apt; on macOS it obtains GNU Make, LLVM/Clang, CMake, Boost, and libcurl through Homebrew. Other Linux distributions can use their native package manager before invoking the launcher. Google Test is required to configure the shared CMake tree. These tools run as separate build processes and the bootstrap never places them into the application output. The POSIX libcurl TLS backend remains a separate runtime license review before packaging.

The installer release is pinned, while pacman package versions follow the signed MSYS2 repositories at build time; this provides verified downloads but not a bit-for-bit reproducible toolchain. The installer is downloaded from the official MSYS2 GitHub release and checked against the release SHA-256 digest recorded in `bootstrap-toolchain.ps1`. For higher-assurance or offline builds, verify the installer signature against the fingerprint published by the [official MSYS2 installer guide](https://www.msys2.org/docs/installer/) and maintain an approved package snapshot internally.

Build Windows x64 with `./build.ps1 build`; run all tests with `./build.ps1 test`, or select affected targets with `./build.ps1 test-affected -TestTargets hermit_test_core -TestFilter 'ParseCommandLine.*'`. CMake 3.20 or newer is required. The Windows bootstrap supports x64 with MinGW-w64 GCC. On POSIX, `bash ./bootstrap-posix-toolchain.sh verify` obtains tools/dependencies and builds the application plus all tests. `.github/workflows/windows-build.yml` uses the Windows bootstrap to build the application, build and run all tests, and record toolchain package versions and linked runtime DLLs. `.github/workflows/posix-build.yml` uses the POSIX bootstrap on Ubuntu 24.04 and macOS 15, records compiler/Make/CMake versions, and lists the executable's linked runtime libraries for TLS backend/license review. Confirm successful runs on all three platforms and review those logs before declaring the matrix and dependency audit verified. Any compiler, TLS backend, or runtime packaging change requires a fresh license review.



