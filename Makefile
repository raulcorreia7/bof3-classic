# Breath of Fire III Classic: build, run, test, and format targets driven by CMakePresets.json.
PRESET ?= linux-x64
RELEASE_PRESET ?= linux-x64-release
BUILD_DIR := build/$(PRESET)
GAME_BIN := $(BUILD_DIR)/bin/bof3-classic
CMAKE_ARGS ?=
JOBS ?= $(shell nproc 2>/dev/null || echo 4)
LINT_JOBS ?=
override LINT_WORKERS := $(if $(filter 1,$(JOBS) $(LINT_JOBS) $(HEAVY_JOBS)),1,2)
DISC ?=
CLANG_FORMAT ?= $(shell command -v clang-format || echo "uvx --quiet clang-format@20.1.8")
CLANG_TIDY ?= clang-tidy

.DEFAULT_GOAL := help
.PHONY: help presets build debug release headers tests test run format format-check lint check clean distclean

##@ Start
help: ## Show this list.
	@echo "bof3-classic: minimal 1:1 native PC port"
	@awk 'BEGIN{FS=":.*## "} /^##@/{printf "\n%s\n", substr($$0,5)} /^[a-z0-9-]+:.*## /{printf "  %-17s %s\n", $$1, $$2}' $(MAKEFILE_LIST)
	@echo
	@echo "Variables: PRESET=$(PRESET) (CMake preset), RELEASE_PRESET=$(RELEASE_PRESET), JOBS=$(JOBS), DISC=<.cue or folder>, CHECK=1 (format: verify only), CMAKE_ARGS=..."

presets: ## List CMake configure presets available on this host (default PRESET=linux-x64).
	@cmake --list-presets
	@echo ""
	@echo "Default PRESET=$(PRESET)."

##@ Build
$(BUILD_DIR)/build.ninja:
	cmake --preset $(PRESET) $(CMAKE_ARGS)

build: $(BUILD_DIR)/build.ninja ## Build bof3-classic and the game module for PRESET into build/<preset>/bin.
	cmake --build --preset $(PRESET) --target bof3-classic bof3_game_module $(if $(JOBS),-j $(JOBS))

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

##@ Check
format: ## Format C/C++ sources; CHECK=1 only verifies.
	@git ls-files -z 'src/*.c' 'src/*.cpp' 'src/*.h' 'tests/*.cpp' 'tests/*.h' | \
		xargs -0 -r $(CLANG_FORMAT) $(if $(filter 1,$(CHECK)),--dry-run --Werror,-i)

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
clean: ## Remove the build folder.
	rm -rf build

distclean: clean ## Same as clean: build/ holds every generated file.
