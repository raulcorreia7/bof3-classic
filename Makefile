# Breath of Fire III Classic: build, run, test, and format targets driven by CMakePresets.json.
ifeq ($(OS),Windows_NT)
  HOST_PRESET := windows-x64-mingw
  HOST_RELEASE_PRESET := windows-x64-mingw
  EXE_EXT := .exe
else
  HOST_OS := $(shell uname -s 2>/dev/null || echo Linux)
  HOST_ARCH := $(shell uname -m 2>/dev/null || echo x86_64)
  EXE_EXT :=
  ifeq ($(HOST_OS),Darwin)
    ifeq ($(HOST_ARCH),arm64)
      HOST_PRESET := macos-arm64
    else
      HOST_PRESET := macos-x64
    endif
    HOST_RELEASE_PRESET := $(HOST_PRESET)
  else
    HOST_PRESET := linux-x64
    HOST_RELEASE_PRESET := linux-x64-release
  endif
endif

PRESET ?= $(HOST_PRESET)
RELEASE_PRESET ?= $(HOST_RELEASE_PRESET)
BUILD_DIR := build/$(PRESET)
GAME_BIN := $(BUILD_DIR)/bin/bof3-classic$(EXE_EXT)
BOF3_DECOMP_DIR ?= $(abspath third_party/bof3-decomp)
CMAKE_ARGS ?=
JOBS ?= $(shell nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 4)
LINT_JOBS ?=
override LINT_WORKERS := $(or $(LINT_JOBS),$(HEAVY_JOBS),$(JOBS))
DISC ?=
PYTHON ?= $(or $(shell command -v python3 2>/dev/null),$(shell command -v python 2>/dev/null),python3)
CLANG_FORMAT ?= $(if $(shell command -v clang-format 2>/dev/null),clang-format,uvx --quiet clang-format@23.1.8)
CLANG_TIDY ?= clang-tidy
ANDROID_HOME ?= $(HOME)/Android/sdk
ANDROID_NDK_VERSION := 30.0.16248370
ANDROID_NDK_HOME ?= $(if $(wildcard $(ANDROID_HOME)/ndk/$(ANDROID_NDK_VERSION)/build/cmake/android.toolchain.cmake),$(ANDROID_HOME)/ndk/$(ANDROID_NDK_VERSION),$(if $(wildcard /opt/android-ndk/build/cmake/android.toolchain.cmake),/opt/android-ndk,$(ANDROID_HOME)/ndk/$(ANDROID_NDK_VERSION)))
ANDROID_ABI ?= arm64-v8a
ANDROID_BUILD_DIR ?= $(if $(filter arm64-v8a,$(ANDROID_ABI)),build/android-arm64,build/android-$(ANDROID_ABI))
ANDROID_TEST_DIR := build/android-tests
ANDROID_PYTHON ?= $(PYTHON)

.DEFAULT_GOAL := help
.PHONY: help presets setup sync doctor build debug release headers tests test run format format-check lint check android android-test clean distclean

##@ Start
help: ## Show this list.
	@echo "bof3-classic: minimal 1:1 native PC port"
	@awk 'BEGIN{FS=":.*## "} /^##@/{printf "\n%s\n", substr($$0,5)} /^[a-z0-9-]+:.*## /{printf "  %-17s %s\n", $$1, $$2}' $(MAKEFILE_LIST)
	@echo
	@echo "Variables: PRESET=$(PRESET) (CMake preset), RELEASE_PRESET=$(RELEASE_PRESET), JOBS=$(JOBS), DISC=<.cue or folder>, CHECK=1 (format: verify only), CMAKE_ARGS=..."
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
	cmake --preset $(PRESET) $(CMAKE_ARGS)

build: $(BUILD_DIR)/build.ninja ## Build bof3-classic and the game module for PRESET into build/<preset>/bin.
	cmake --build --preset $(PRESET) --target bof3-classic $(if $(filter android-%,$(PRESET)),,bof3_game_module) $(if $(JOBS),-j $(JOBS))

debug: build ## Alias for build (Debug preset).

release: ## Build the optimized game binary for RELEASE_PRESET into build/<release preset>/bin.
	$(MAKE) build PRESET=$(RELEASE_PRESET)

headers: $(BUILD_DIR)/build.ninja ## Verify interface header sets for PRESET.
	cmake --build --preset $(PRESET) --target all_verify_interface_header_sets $(if $(JOBS),-j $(JOBS))

tests: $(BUILD_DIR)/build.ninja ## Build all test binaries and modules for PRESET into build/<preset>/tests.
	cmake --build --preset $(PRESET) $(if $(JOBS),-j $(JOBS))

##@ Run and test
run: build ## Run bof3-classic (pass DISC=<.cue or folder> if not in classic.cfg).
	$(GAME_BIN) $(if $(DISC),"$(DISC)")

test: tests ## Build and run all unit and smoke tests.
	ctest --preset $(PRESET) --output-on-failure $(if $(JOBS),-j $(JOBS))

android: ## Build test-signed Classic APK: ANDROID_ABI=arm64-v8a|x86_64.
	ANDROID_NDK_HOME="$(ANDROID_NDK_HOME)" cmake --preset android-arm64 -B "$(ANDROID_BUILD_DIR)" \
		-DANDROID_ABI=$(ANDROID_ABI) -DFETCHCONTENT_SOURCE_DIR_DECOMP="$(abspath third_party/bof3-decomp)" \
		-DBOF3_ANDROID_APP=ON -DPython3_EXECUTABLE="$(ANDROID_PYTHON)" $(CMAKE_ARGS)
	cmake --build "$(ANDROID_BUILD_DIR)" --target bof3-classic $(if $(JOBS),-j $(JOBS))
	ANDROID_HOME="$(ANDROID_HOME)" ANDROID_NDK_HOME="$(ANDROID_NDK_HOME)" \
		"$(PYTHON)" android/build.py "$(ANDROID_BUILD_DIR)" --test-sign

android-test: ## Test Android disc import and SDK discovery on host.
	javac --release 11 -d $(ANDROID_TEST_DIR) android/Disc.java android/tests/DiscTest.java
	java -cp $(ANDROID_TEST_DIR) org.bof3.port.DiscTest
	"$(PYTHON)" -m unittest discover -s android/tests

##@ Check
format: ## Format C/C++ sources; CHECK=1 only verifies.
	@git ls-files -z 'src/*.c' 'src/*.cpp' 'src/*.h' 'tests/*.cpp' 'tests/*.h' | \
		xargs -0 -r -P $(JOBS) -n 32 $(CLANG_FORMAT) $(if $(filter 1,$(CHECK)),--dry-run --Werror,-i)

format-check: ## Verify C/C++ formatting.
	$(MAKE) format CHECK=1

lint: $(BUILD_DIR)/build.ninja ## Run clang-tidy on classic C++ sources (excludes decomp and PsyQ).
	@git ls-files -z 'src/*.cpp' 'tests/*.cpp' | \
		xargs -0 -r -P $(LINT_WORKERS) -n 1 $(CLANG_TIDY) -p $(BUILD_DIR) --quiet

check: ## Run format check, build, header verification, lint, and tests.
	$(MAKE) format CHECK=1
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
