#!/usr/bin/env bash
set -euo pipefail

target=${1:-build}
case "$target" in
    build|test|test-affected|check-cli-option-inventory|check-runtime-dispatch|toolchain-info|verify|clean) ;;
    *)
        printf 'Usage: %s [build|test|test-affected|check-cli-option-inventory|check-runtime-dispatch|toolchain-info|verify|clean]\n' "$0" >&2
        exit 2
        ;;
esac

repo_root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
cd "$repo_root"

if [[ "$target" == test-affected && -z "${TEST_TARGETS:-}" ]]; then
    printf 'Set TEST_TARGETS to the affected hermit_test_* target names.\n' >&2
    exit 2
fi

if [[ "$(uname -s)" == Linux ]]; then
    if ! command -v apt-get >/dev/null 2>&1; then
        printf 'Automatic POSIX toolchain bootstrap currently requires apt-get on Linux.\n' >&2
        exit 1
    fi
    packages=(cmake g++ make ccache libboost-all-dev libcurl4-openssl-dev)
    packages+=(libgtest-dev)
    if ! installed_packages=$(dpkg-query -W -f='${Package} ${db:Status-Abbrev}\n'); then
        printf 'Could not query installed dpkg packages.\n' >&2
        exit 1
    fi
    installed_package_status=$'\n'"$installed_packages"$'\n'
    missing_packages=()
    for package in "${packages[@]}"; do
        if [[ "$installed_package_status" != *$'\n'"$package ii "* ]]; then
            missing_packages+=("$package")
        fi
    done
    if ((${#missing_packages[@]} > 0)); then
        if [[ ${EUID:-$(id -u)} -eq 0 ]]; then
            apt=(apt-get)
        elif command -v sudo >/dev/null 2>&1; then
            apt=(sudo apt-get)
        else
            printf 'Install missing packages with apt-get as root, or provide sudo access.\n' >&2
            exit 1
        fi
        "${apt[@]}" update
        "${apt[@]}" install --yes "${missing_packages[@]}"
    fi
    make_command=/usr/bin/make
    cmake_command=/usr/bin/cmake
    compiler=${CXX:-/usr/bin/g++}
    prefix=
curl_root=
elif [[ "$(uname -s)" == Darwin ]]; then
    if ! command -v brew >/dev/null 2>&1; then
        printf 'Install Homebrew before using automatic macOS toolchain bootstrap.\n' >&2
        exit 1
    fi
    packages=(boost ccache cmake curl llvm make)
    packages+=(googletest)
    if ! installed_formulae=$(brew list --formula); then
        printf 'Could not query installed Homebrew formulae.\n' >&2
        exit 1
    fi
    installed_formulae=$'\n'"$installed_formulae"$'\n'
    missing_packages=()
    for package in "${packages[@]}"; do
        if [[ "$installed_formulae" != *$'\n'"$package"$'\n'* ]]; then
            missing_packages+=("$package")
        fi
    done
    if ((${#missing_packages[@]} > 0)); then
        brew install "${missing_packages[@]}"
    fi
    prefix=$(brew --prefix)
    curl_root=$(brew --prefix curl)
    make_command="$(brew --prefix make)/libexec/gnubin/make"
    cmake_command="$(brew --prefix cmake)/bin/cmake"
    compiler="$(brew --prefix llvm)/bin/clang++"
else
    printf 'Automatic toolchain bootstrap supports Linux and macOS.\n' >&2
    exit 1
fi

if [[ ! -x "$make_command" ]]; then
    printf 'GNU Make was not found at %s.\n' "$make_command" >&2
    exit 1
fi
if ! command -v "$compiler" >/dev/null 2>&1 && [[ ! -x "$compiler" ]]; then
    printf 'C++ compiler was not found: %s\n' "$compiler" >&2
    exit 1
fi

export CMAKE_GENERATOR='Unix Makefiles'
export CMAKE="$cmake_command"
export PATH="$(dirname -- "$cmake_command"):$PATH"
export CMAKE_ARGS="${CMAKE_ARGS:+$CMAKE_ARGS }-DCMAKE_CXX_COMPILER=$compiler -DCMAKE_MAKE_PROGRAM=$make_command"
if [[ -n "$prefix" ]]; then
    export CMAKE_ARGS="$CMAKE_ARGS -DCMAKE_PREFIX_PATH=$prefix"
fi
if [[ -n "$curl_root" ]]; then
    export CURL_ROOT="$curl_root"
fi
export BUILD_DIR=${BUILD_DIR:-build-posix}
export TEST_BUILD_DIR=${TEST_BUILD_DIR:-$BUILD_DIR}

"$make_command" --version
"$compiler" --version
"$cmake_command" --version
ctest --version
if [[ "$target" == toolchain-info ]]; then
    exit 0
elif [[ "$target" == verify ]]; then
    "$make_command" build
    "$make_command" test
else
    "$make_command" "$target"
fi
