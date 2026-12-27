.PHONY: all configure build build-library build-replay ensure-build configure-tests ensure-tests build-tests test test-affected test-package test-all check-cli-option-inventory check-runtime-dispatch test-integration-gates clean

BUILD_DIR ?= build-network
TEST_BUILD_DIR ?= $(BUILD_DIR)
CMAKE ?= cmake
CMAKE_GENERATOR ?= Unix Makefiles
CMAKE_CXX_COMPILER_LAUNCHER ?= $(shell launcher_path=$$(command -v ccache 2>/dev/null); \
	if test -n "$$launcher_path" && command -v cygpath >/dev/null 2>&1; then \
		launcher_path=$$(cygpath -m "$$launcher_path"); \
		launcher_path=$${launcher_path%.exe}; \
	fi; \
	printf '%s' "$$launcher_path")
CMAKE_BUILD_TYPE ?= Release
CMAKE_RELEASE_FLAGS ?= -O1 -DNDEBUG -pipe
CMAKE_ARGS ?=
override LOGICAL_CPUS := $(shell nproc 2>/dev/null || getconf _NPROCESSORS_ONLN 2>/dev/null || sysctl -n hw.logicalcpu 2>/dev/null || (test -n "$$NUMBER_OF_PROCESSORS" && printf '%s' "$$NUMBER_OF_PROCESSORS") || printf 1)
BUILD_JOBS ?= $(LOGICAL_CPUS)
override BUILD_JOBS := $(shell requested='$(BUILD_JOBS)'; logical='$(LOGICAL_CPUS)'; \
	if ! test "$$logical" -ge 0 2>/dev/null; then logical=1; fi; \
	if test "$$logical" -lt 1; then logical=1; fi; \
	limit=$$((logical / 2 - 1)); if test "$$limit" -lt 1; then limit=1; fi; \
	if ! test "$$requested" -ge 0 2>/dev/null; then requested=1; fi; \
	if test "$$requested" -lt 1; then requested=1; fi; \
	if test "$$requested" -gt "$$limit"; then requested=$$limit; fi; \
	printf '%s' "$$requested")
CMAKE_BUILD_SYSTEM_FILE ?= $(if $(findstring Ninja,$(CMAKE_GENERATOR)),build.ninja,Makefile)
TEST_TARGETS ?=
TEST_FILTER ?=*
CTEST_JOBS ?= $(if $(filter 1 2 3,$(BUILD_JOBS)),$(BUILD_JOBS),4)
empty :=
space := $(empty) $(empty)
TEST_TARGET_REGEX = ^($(subst $(space),|,$(strip $(TEST_TARGETS))))$$

all: build

configure:
	"$(CMAKE)" -G "$(CMAKE_GENERATOR)" -S . -B "$(BUILD_DIR)" -DCMAKE_BUILD_TYPE=$(CMAKE_BUILD_TYPE) -DCMAKE_CXX_FLAGS_RELEASE="$(CMAKE_RELEASE_FLAGS)" -DCMAKE_CXX_COMPILER_LAUNCHER="$(CMAKE_CXX_COMPILER_LAUNCHER)" -DHERMIT_BUILD_TESTS=ON $(CMAKE_ARGS)

ensure-build:
	@if test -f "$(BUILD_DIR)/$(CMAKE_BUILD_SYSTEM_FILE)" \
		&& test -f "$(BUILD_DIR)/CMakeCache.txt"; then \
		cache_generator=; cache_build_type=; cache_release_flags=; cache_launcher=; cache_tests=; cache_carriage_return=$$(printf '\r'); \
		while IFS= read -r cache_line; do \
			cache_line=$${cache_line%"$$cache_carriage_return"}; \
			case "$$cache_line" in \
				CMAKE_GENERATOR:INTERNAL=*) cache_generator=$${cache_line#*=} ;; \
				CMAKE_BUILD_TYPE:STRING=*|CMAKE_BUILD_TYPE:UNINITIALIZED=*) cache_build_type=$${cache_line#*=} ;; \
				CMAKE_CXX_FLAGS_RELEASE:STRING=*|CMAKE_CXX_FLAGS_RELEASE:UNINITIALIZED=*) cache_release_flags=$${cache_line#*=} ;; \
				CMAKE_CXX_COMPILER_LAUNCHER:STRING=*|CMAKE_CXX_COMPILER_LAUNCHER:UNINITIALIZED=*) cache_launcher=$${cache_line#*=} ;; \
				HERMIT_BUILD_TESTS:BOOL=*) cache_tests=$${cache_line#*=} ;; \
			esac; \
		done < "$(BUILD_DIR)/CMakeCache.txt"; \
		if test "$$cache_generator" = "$(CMAKE_GENERATOR)" && test "$$cache_build_type" = "$(CMAKE_BUILD_TYPE)" && test "$$cache_release_flags" = "$(CMAKE_RELEASE_FLAGS)" && test "$$cache_launcher" = "$(CMAKE_CXX_COMPILER_LAUNCHER)" && test "$$cache_tests" = ON; then :; else $(MAKE) configure; fi; \
	else $(MAKE) configure; fi

build: ensure-build
	"$(CMAKE)" --build "$(BUILD_DIR)" --config $(CMAKE_BUILD_TYPE) --parallel $(BUILD_JOBS)

build-library: configure
	"$(CMAKE)" --build "$(BUILD_DIR)" --config $(CMAKE_BUILD_TYPE) --target hermit_shared --parallel $(BUILD_JOBS)

build-replay: configure
	"$(CMAKE)" --build "$(BUILD_DIR)" --config $(CMAKE_BUILD_TYPE) --target hermit_backend_replay --parallel $(BUILD_JOBS)

configure-tests:
	"$(CMAKE)" -G "$(CMAKE_GENERATOR)" -S . -B "$(TEST_BUILD_DIR)" -DCMAKE_BUILD_TYPE=$(CMAKE_BUILD_TYPE) -DCMAKE_CXX_FLAGS_RELEASE="$(CMAKE_RELEASE_FLAGS)" -DCMAKE_CXX_COMPILER_LAUNCHER="$(CMAKE_CXX_COMPILER_LAUNCHER)" -DHERMIT_BUILD_TESTS=ON $(CMAKE_ARGS)

ensure-tests:
	@if test -f "$(TEST_BUILD_DIR)/$(CMAKE_BUILD_SYSTEM_FILE)" \
		&& test -f "$(TEST_BUILD_DIR)/CMakeCache.txt"; then \
		cache_generator=; cache_build_type=; cache_release_flags=; cache_launcher=; cache_tests=; cache_carriage_return=$$(printf '\r'); \
		while IFS= read -r cache_line; do \
			cache_line=$${cache_line%"$$cache_carriage_return"}; \
			case "$$cache_line" in \
				CMAKE_GENERATOR:INTERNAL=*) cache_generator=$${cache_line#*=} ;; \
				CMAKE_BUILD_TYPE:STRING=*|CMAKE_BUILD_TYPE:UNINITIALIZED=*) cache_build_type=$${cache_line#*=} ;; \
				CMAKE_CXX_FLAGS_RELEASE:STRING=*|CMAKE_CXX_FLAGS_RELEASE:UNINITIALIZED=*) cache_release_flags=$${cache_line#*=} ;; \
				CMAKE_CXX_COMPILER_LAUNCHER:STRING=*|CMAKE_CXX_COMPILER_LAUNCHER:UNINITIALIZED=*) cache_launcher=$${cache_line#*=} ;; \
				HERMIT_BUILD_TESTS:BOOL=*) cache_tests=$${cache_line#*=} ;; \
			esac; \
		done < "$(TEST_BUILD_DIR)/CMakeCache.txt"; \
		if test "$$cache_generator" = "$(CMAKE_GENERATOR)" && test "$$cache_build_type" = "$(CMAKE_BUILD_TYPE)" && test "$$cache_release_flags" = "$(CMAKE_RELEASE_FLAGS)" && test "$$cache_launcher" = "$(CMAKE_CXX_COMPILER_LAUNCHER)" && test "$$cache_tests" = ON; then :; else $(MAKE) configure-tests; fi; \
	else $(MAKE) configure-tests; fi

build-tests: ensure-tests
	"$(CMAKE)" --build "$(TEST_BUILD_DIR)" --config $(CMAKE_BUILD_TYPE) --target hermit_tests --parallel $(BUILD_JOBS)

test: build-tests
	ctest --test-dir "$(TEST_BUILD_DIR)" --output-on-failure --no-tests=error --parallel $(CTEST_JOBS)

test-package: ensure-tests
	"$(CMAKE)" --build "$(TEST_BUILD_DIR)" --config $(CMAKE_BUILD_TYPE) --target hermit_shared hermit --parallel $(BUILD_JOBS)
	ctest --test-dir "$(TEST_BUILD_DIR)" --output-on-failure --no-tests=error --tests-regex "^hermit_library_package$$"

test-all: test

check-cli-option-inventory:
	"$(CMAKE)" -P scripts/check_cli_option_inventory.cmake

check-runtime-dispatch:
	"$(CMAKE)" -P scripts/check_runtime_dispatch_coverage.cmake

test-integration-gates: ensure-build
	pwsh -NoProfile -File scripts/test-integration-gates.ps1 -CMake "$(CMAKE)" -BuildDirectory "$(BUILD_DIR)"

test-affected: ensure-tests
	$(if $(strip $(TEST_TARGETS)),,$(error Set TEST_TARGETS to the affected hermit_test_* target names))
	@for target in $(TEST_TARGETS); do \
		if test ! -d "$(TEST_BUILD_DIR)/CMakeFiles/$$target.dir"; then \
			$(MAKE) configure-tests || exit $$?; break; \
		fi; \
	done
	"$(CMAKE)" --build "$(TEST_BUILD_DIR)" --config $(CMAKE_BUILD_TYPE) --target $(TEST_TARGETS) --parallel $(BUILD_JOBS)
	"$(CMAKE)" -E env GTEST_FILTER="$(TEST_FILTER)" ctest --test-dir "$(TEST_BUILD_DIR)" --output-on-failure --no-tests=error --parallel $(CTEST_JOBS) --tests-regex "$(TEST_TARGET_REGEX)"

clean:
	"$(CMAKE)" -E rm -rf "$(BUILD_DIR)" "$(TEST_BUILD_DIR)"
