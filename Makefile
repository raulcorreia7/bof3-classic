# Breath of Fire III Classic: build, run, test, and format targets.
BUILD_DIR ?= build
RELEASE_DIR ?= build-release
BUILD_TYPE ?= RelWithDebInfo
CMAKE_ARGS ?=
JOBS ?= $(shell nproc 2>/dev/null || echo 4)
LINT_JOBS ?=
LINT_WORKERS = $(shell if [ '$(JOBS)' = 1 ] || [ '$(LINT_JOBS)' = 1 ] || [ '$(HEAVY_JOBS)' = 1 ]; then echo 1; else echo 2; fi)
DISC ?=
CLANG_FORMAT ?= $(shell command -v clang-format || echo "uvx --quiet clang-format@20.1.8")
CLANG_TIDY ?= clang-tidy

.DEFAULT_GOAL := help
.PHONY: help build release run test format lint check clean distclean

##@ Start
help: ## Show this list.
	@echo "bof3-classic: minimal 1:1 native PC port"
	@awk 'BEGIN{FS=":.*## "} /^##@/{printf "\n%s\n", substr($$0,5)} /^[a-z0-9-]+:.*## /{printf "  %-14s %s\n", $$1, $$2}' $(MAKEFILE_LIST)
	@echo
	@echo "Variables: BUILD_DIR=$(BUILD_DIR), BUILD_TYPE=$(BUILD_TYPE), JOBS=$(JOBS), DISC=<.cue or folder>, CHECK=1 (format: verify only), CMAKE_ARGS=..."

##@ Build
$(BUILD_DIR)/build.ninja:
	cmake -S . -B $(BUILD_DIR) -G Ninja -DCMAKE_BUILD_TYPE=$(BUILD_TYPE) $(CMAKE_ARGS)

build: $(BUILD_DIR)/build.ninja ## Build bof3-classic into BUILD_DIR (default: build).
	cmake --build $(BUILD_DIR) $(if $(JOBS),-j $(JOBS))

release: ## Build an optimized Release binary into RELEASE_DIR (default: build-release).
	cmake -S . -B $(RELEASE_DIR) -G Ninja -DCMAKE_BUILD_TYPE=Release $(CMAKE_ARGS)
	cmake --build $(RELEASE_DIR) $(if $(JOBS),-j $(JOBS))

##@ Run and test
run: build ## Run bof3-classic (pass DISC=<.cue or folder> if not in classic.cfg).
	./$(BUILD_DIR)/bof3-classic $(if $(DISC),"$(DISC)")

test: build ## Run all unit and smoke tests.
	ctest --test-dir $(BUILD_DIR) --output-on-failure $(if $(JOBS),-j $(JOBS))

##@ Check
format: ## Format C/C++ sources; CHECK=1 only verifies.
	@git ls-files -z 'src/*.c' 'src/*.cpp' 'src/*.h' 'tests/*.cpp' 'tests/*.h' | \
		xargs -0 -r $(CLANG_FORMAT) $(if $(filter 1,$(CHECK)),--dry-run --Werror,-i)

lint: $(BUILD_DIR)/build.ninja ## Run clang-tidy on classic C++ sources (excludes decomp and PsyQ).
	@git ls-files -z 'src/*.cpp' 'tests/*.cpp' | \
		xargs -0 -r -P $(LINT_WORKERS) -n 1 $(CLANG_TIDY) -p $(BUILD_DIR) --quiet

check: ## Run format check, build, lint, and tests.
	$(MAKE) format CHECK=1
	$(MAKE) test
	$(MAKE) lint

##@ Housekeeping
clean: ## Remove build directories.
	rm -rf $(BUILD_DIR) $(RELEASE_DIR)

distclean: clean ## Same as clean: build directories hold all generated files.
