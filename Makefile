# Breath of Fire III Classic: build, run, test, and format targets driven by CMakePresets.json.
ifeq ($(OS),Windows_NT)
  HOST_PRESET := windows-x64-mingw
  HOST_RELEASE_PRESET := windows-x64-mingw-release
  EXE_EXT := .exe
else
  HOST_OS := $(shell uname -s 2>/dev/null || echo Linux)
  EXE_EXT :=
  ifeq ($(HOST_OS),Darwin)
    HOST_PRESET := macos-arm64
    HOST_RELEASE_PRESET := macos-arm64-release
  else
    HOST_PRESET := linux-dev
    HOST_RELEASE_PRESET := linux-x64-release
  endif
endif

PRESET ?= $(HOST_PRESET)
RELEASE_PRESET ?= $(HOST_RELEASE_PRESET)
BUILD_DIR := build/$(PRESET)
GAME_BIN := $(BUILD_DIR)/bin/bof3-classic$(EXE_EXT)
BOF3_DECOMP_DIR ?= $(abspath third_party/bof3-decomp)
CMAKE_ARGS ?=
_HOST_CPUS := $(shell nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 4)
JOBS ?= $(if $(BOF3_MAX_JOBS),$(shell [ "$(BOF3_MAX_JOBS)" -lt "$(_HOST_CPUS)" ] 2>/dev/null && echo "$(BOF3_MAX_JOBS)" || echo "$(_HOST_CPUS)"),$(_HOST_CPUS))
LOAD_LIMIT ?= $(or $(BOF3_LOAD_LIMIT),$(JOBS))
NINJA_LOAD := $(if $(filter Windows_NT,$(OS)),,-- -l $(LOAD_LIMIT))
LINT_JOBS ?=
override LINT_WORKERS := $(or $(LINT_JOBS),$(JOBS))
HEADERS_PRESET ?= $(if $(filter linux-dev,$(PRESET)),linux-x64,$(PRESET))
LINT_PRESET ?= $(if $(filter linux-dev,$(PRESET)),linux-x64,$(PRESET))
LINT_BUILD_DIR := build/$(LINT_PRESET)
DECOMP_CMAKE_ARG := $(if $(wildcard $(BOF3_DECOMP_DIR)),-DFETCHCONTENT_SOURCE_DIR_DECOMP="$(BOF3_DECOMP_DIR)")
DISC ?=
PYTHON ?= $(or $(shell command -v python3 2>/dev/null),$(shell command -v python 2>/dev/null),python3)
CLANG_FORMAT ?= $(if $(findstring version 23.,$(shell clang-format --version 2>/dev/null)),clang-format,uvx --quiet clang-format@23.1.8)
CLANG_TIDY ?= clang-tidy
DPRINT ?= $(if $(shell command -v dprint 2>/dev/null),dprint,npx --yes dprint@0.67.1)
RUFF ?= $(if $(shell command -v ruff 2>/dev/null),ruff,uvx --quiet ruff@0.17.8)
RIPWIRE_BASE ?=
ANDROID_HOME ?= $(HOME)/Android/sdk
ANDROID_NDK_VERSION := 30.0.16248370
ANDROID_NDK_HOME ?= $(if $(wildcard $(ANDROID_HOME)/ndk/$(ANDROID_NDK_VERSION)/build/cmake/android.toolchain.cmake),$(ANDROID_HOME)/ndk/$(ANDROID_NDK_VERSION),$(if $(wildcard /opt/android-ndk/build/cmake/android.toolchain.cmake),/opt/android-ndk,$(ANDROID_HOME)/ndk/$(ANDROID_NDK_VERSION)))
ANDROID_ABI ?= arm64-v8a
ANDROID_BUILD_DIR ?= $(if $(filter arm64-v8a,$(ANDROID_ABI)),build/android-arm64,build/android-$(ANDROID_ABI))
ANDROID_PYTHON ?= $(PYTHON)

.DEFAULT_GOAL := help
.PHONY: help presets setup sync doctor build dev debug release headers tests test test-dev run format format-check lint check-fast preflight check android android-test clean distclean

##@ Start
help: ## Show this list.
	@echo "bof3-classic: minimal 1:1 native PC port"
	@awk 'BEGIN{FS=":.*## "} /^##@/{printf "\n%s\n", substr($$0,5)} /^[a-z0-9-]+:.*## /{printf "  %-17s %s\n", $$1, $$2}' $(MAKEFILE_LIST)
	@echo
	@echo "Variables: PRESET=$(PRESET), RELEASE_PRESET=$(RELEASE_PRESET), JOBS=$(JOBS), DISC=<.cue or folder>, CHECK=1, CMAKE_ARGS=..."
	@echo "  BOF3_DECOMP_DIR, ANDROID_ABI=arm64-v8a|x86_64, ANDROID_HOME and ANDROID_NDK_HOME (android)."

presets: ## List CMake configure presets available on this host.
	@cmake --list-presets
	@echo ""
	@echo "Default PRESET=$(PRESET)."

setup: ## Fetch the PsyZ, SDL3, and bof3-decomp submodules.
	git submodule update --init $(if $(filter true,$(CI)),--depth 1) third_party/psyz third_party/SDL third_party/bof3-decomp

sync: ## Align the initialized submodules with their recorded commits.
	git submodule sync -- third_party/psyz third_party/SDL third_party/bof3-decomp
	git submodule update --checkout -- third_party/psyz third_party/SDL third_party/bof3-decomp

##@ Build
$(BUILD_DIR)/build.ninja:
	cmake --preset $(PRESET) $(DECOMP_CMAKE_ARG) $(CMAKE_ARGS)

build: $(BUILD_DIR)/build.ninja ## Build bof3-classic and the game module for PRESET into build/<preset>/bin.
	@targets=""; \
	if ninja -C "$(BUILD_DIR)" -t query bof3-classic >/dev/null 2>&1; then targets="bof3-classic"; fi; \
	if ninja -C "$(BUILD_DIR)" -t query bof3_game_module >/dev/null 2>&1; then targets="$$targets bof3_game_module"; fi; \
	if [ -n "$$targets" ]; then \
		cmake --build --preset $(PRESET) --target $$targets $(if $(JOBS),-j $(JOBS)) $(NINJA_LOAD); \
	else \
		cmake --build --preset $(PRESET) $(if $(JOBS),-j $(JOBS)) $(NINJA_LOAD); \
	fi

dev: ## Configure (if needed) and build the fast linux-dev preset.
	@if [ ! -f build/linux-dev/build.ninja ]; then cmake --preset linux-dev $(DECOMP_CMAKE_ARG) $(CMAKE_ARGS); fi
	cmake --build --preset linux-dev $(if $(JOBS),-j $(JOBS)) $(NINJA_LOAD)

debug: build ## Alias for build (Debug preset).

release: ## Build the optimized game binary for RELEASE_PRESET into build/<release preset>/bin.
	$(MAKE) build PRESET=$(RELEASE_PRESET)

headers: ## Verify interface header sets for HEADERS_PRESET (defaults to linux-x64 on Linux).
	@if [ ! -f "build/$(HEADERS_PRESET)/build.ninja" ]; then cmake --preset $(HEADERS_PRESET) $(DECOMP_CMAKE_ARG) $(CMAKE_ARGS); fi
	cmake --build --preset $(HEADERS_PRESET) --target all_verify_interface_header_sets $(if $(JOBS),-j $(JOBS)) $(NINJA_LOAD)

tests: $(BUILD_DIR)/build.ninja ## Build all test binaries and modules for PRESET into build/<preset>/tests.
	cmake --build --preset $(PRESET) $(if $(JOBS),-j $(JOBS)) $(NINJA_LOAD)

##@ Run and test
run: build ## Run bof3-classic (pass DISC=<.cue or folder> if not in classic.cfg).
	$(GAME_BIN) $(if $(DISC),"$(DISC)")

test: tests ## Build and run all unit and smoke tests.
	SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy ctest --preset $(PRESET) --output-on-failure $(if $(JOBS),-j $(JOBS)) --test-load $(LOAD_LIMIT)

test-dev: dev ## Build and run unit tests for linux-dev.
	SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy ctest --preset linux-dev --output-on-failure $(if $(JOBS),-j $(JOBS)) --test-load $(LOAD_LIMIT)

android: ## Build test-signed Classic APK: ANDROID_ABI=arm64-v8a|x86_64.
	ANDROID_NDK_HOME="$(ANDROID_NDK_HOME)" cmake --preset android-arm64 -B "$(ANDROID_BUILD_DIR)" \
		-DANDROID_ABI=$(ANDROID_ABI) $(DECOMP_CMAKE_ARG) \
		-DBOF3_ANDROID_APP=ON -DPython3_EXECUTABLE="$(ANDROID_PYTHON)" $(CMAKE_ARGS)
	cmake --build "$(ANDROID_BUILD_DIR)" --target bof3-classic $(if $(JOBS),-j $(JOBS))
	ANDROID_HOME="$(ANDROID_HOME)" ANDROID_NDK_HOME="$(ANDROID_NDK_HOME)" \
		"$(PYTHON)" android/build.py "$(ANDROID_BUILD_DIR)" --test-sign

android-test: ## Test Android resources, packaging, SDK discovery, and Java/DEX compilation.
	"$(PYTHON)" -m unittest discover -s android/tests
	@if command -v javac >/dev/null 2>&1 && [ -d "$(ANDROID_HOME)/build-tools" ] && [ -d "$(ANDROID_HOME)/platforms" ]; then \
		ANDROID_HOME="$(ANDROID_HOME)" "$(PYTHON)" android/build.py --check-java; \
	fi

##@ Check
format: SHELL := bash
format: ## Format C/C++, Python tools and Markdown. CHECK=1 only verifies.
	$(DPRINT) $(if $(filter 1,$(CHECK)),check,fmt) --config-discovery=ignore-descendants
	$(RUFF) format $(if $(filter 1,$(CHECK)),--check) tools
	@git ls-files -z --cached --others --exclude-standard 'src/*.c' 'src/*.cpp' 'src/*.h' 'tests/*.cpp' 'tests/*.h' | \
		while IFS= read -r -d '' f; do [ -f "$$f" ] && printf '%s\0' "$$f"; done | \
		xargs -0 -r -P $(JOBS) -n 32 $(CLANG_FORMAT) $(if $(filter 1,$(CHECK)),--dry-run --Werror,-i)

format-check: ## Verify source and documentation formatting.
	$(MAKE) format CHECK=1

lint: ## Run clang-tidy on Classic C++ sources using LINT_PRESET.
	@if [ ! -f "$(LINT_BUILD_DIR)/build.ninja" ]; then cmake --preset $(LINT_PRESET) $(DECOMP_CMAKE_ARG) $(CMAKE_ARGS); fi
	@cmake --build --preset $(LINT_PRESET) --target bof3_build_info
	@"$(PYTHON)" tools/lint.py --build "$(LINT_BUILD_DIR)" $(if $(filter 1,$(CHANGED)),--changed) --jobs "$(LINT_WORKERS)"

check-fast: ## Fast local checks for formatting, Python, shaders, Android and Ripwire.
	$(RUFF) check tools
	@$(MAKE) --no-print-directory format-check & p1=$$!; \
	$(MAKE) --no-print-directory android-test & p2=$$!; \
	(if command -v glslangValidator >/dev/null 2>&1; then "$(PYTHON)" tools/build_shaders.py --output src/platform/video/psx_spv.h --check; fi) & p3=$$!; \
	(if command -v ripwire >/dev/null 2>&1; then \
		ripwire . --arch=arch_rules.txt && ripwire . --quality-delta$(if $(RIPWIRE_BASE),=$(RIPWIRE_BASE)..HEAD); \
	else echo "Ripwire unavailable. Skipping architecture and quality checks." >&2; fi) & p4=$$!; \
	(if command -v ast-grep >/dev/null 2>&1; then ast-grep scan; fi) & p5=$$!; \
	rc=0; wait $$p1 || rc=1; wait $$p2 || rc=1; wait $$p3 || rc=1; wait $$p4 || rc=1; wait $$p5 || rc=1; exit $$rc

preflight: ## Fast local CI-parity check (check-fast + linux-dev build/test + changed clang-tidy).
	@$(MAKE) --no-print-directory check-fast
	@$(MAKE) --no-print-directory test-dev
	@$(MAKE) --no-print-directory lint CHANGED=1

check: ## Run fast checks, build, header verification, lint, and tests.
	$(MAKE) check-fast
	$(MAKE) build
	$(MAKE) headers
	$(MAKE) lint
	$(MAKE) test

##@ Housekeeping
doctor: ## Report host tools, submodules, decomp, and disc status.
	@cmake -DBOF3_DECOMP_DIR="$(BOF3_DECOMP_DIR)" -P tools/doctor.cmake

clean: ## Remove the build folder.
	rm -rf build

distclean: clean ## Same as clean: build/ holds every generated file.
