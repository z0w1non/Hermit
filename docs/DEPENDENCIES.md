# Dependencies and licenses

Hermit is distributed under the MIT License in the repository root `LICENSE`.

On macOS, the POSIX bootstrap selects Homebrew's `curl` formula through `CURL_ROOT` because Homebrew marks curl keg-only while macOS provides a system curl. The POSIX CI workflow verifies that the built executable links to the Homebrew formula. The transitive runtime dependencies and selected TLS backend still require license review before packaging.

## Components linked or included by the application

| Component | Use | License | Source |
| --- | --- | --- | --- |
| Boost (`program_options`, `url`, `nowide`, `stacktrace`, `log`, `process`, `filesystem`, plus included Boost headers) | CLI parsing, URL handling, streams and runtime utilities | Boost Software License 1.0 | [License text](https://www.boost.org/LICENSE_1_0.txt) |
| libcurl (Linux/macOS HTTPS and WebSocket adapters; minimum 7.86) | HTTPS/WSS requests, redirects, response streaming, and system proxy/certificate integration | curl license (`curl`, MIT/X derivative); preserve curl's copyright and permission notice. The selected TLS backend may add separate license and notice obligations. | [Official license](https://curl.se/docs/copyright.html) |
| nlohmann JSON (vendored under `third_party/`) | JSON parsing and serialization | Upstream project publishes `LICENSE.MIT` (MIT License); preserve the copyright and permission notice shipped with the vendored copy. The vendored version and its exact notice have not been inspected in this audit. | [Upstream MIT license](https://github.com/nlohmann/json/blob/develop/LICENSE.MIT) |
| WinHTTP | Windows HTTPS and WebSocket (`ws://` / `wss://`) adapters | Windows system component; supplied by the target OS/toolchain | [Microsoft WinHTTP](https://learn.microsoft.com/windows/win32/winhttp/about-winhttp) |

Boost's license is permissive and does not require relicensing Hermit. Keep upstream notices when redistributing dependencies. The vendored dependency inventory still needs a complete source and notice audit before producing a third-party notices bundle; this document does not claim that audit is complete.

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



