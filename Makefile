SHELL := /bin/sh

PYTHON ?= python3
PIO ?= pio
CMAKE ?= cmake
CARGO ?= cargo
CARGO_TOOLCHAIN ?= +1.92.0
CLANG_FORMAT ?= clang-format
SCHEMA_CHECK ?= check-jsonschema

HOST_BUILD_DIR ?= build/firmware-host
SIMULATOR := $(HOST_BUILD_DIR)/chain-watcher-sim
CPP_SOURCE_DIRS := firmware/include firmware/src firmware/host firmware/test firmware/boards firmware/fuzz
CPP_SOURCES := $(shell find $(CPP_SOURCE_DIRS) -type f \( -name '*.cpp' -o -name '*.hpp' -o -name '*.h' \) 2>/dev/null | sort)

.DEFAULT_GOAL := help

.PHONY: help bootstrap-check repo-check schema-check format format-check lint test firmware-test firmware-build firmware-merged host-build host-test firmware-sim verify-assets flasher-test flasher-build flasher-audit check clean

help:
	@printf '%s\n' \
	  'Chain Watcher ESP32 developer targets:' \
	  '  bootstrap-check  Validate repository hygiene, JSON, schemas, and fixtures' \
	  '  format           Format project C++ and Rust sources' \
	  '  lint             Check formatting, repository rules, and Rust clippy' \
	  '  test             Run native C++, asset, and Rust tests' \
	  '  firmware-test    Run PlatformIO native tests' \
	  '  firmware-build   Build the generic esp32dev_headless development firmware' \
	  '  firmware-merged  Generate the headless merged image at offset zero' \
	  '  firmware-sim     Build the host simulator and render a local SVG' \
	  '  flasher-test     Run all Rust workspace tests' \
	  '  flasher-build    Build all Rust workspace crates' \
	  '  flasher-audit    Check Rust advisories, licenses, bans, and sources' \
	  '  check            Run all non-hardware validation and builds' \
	  '  clean            Remove only known generated build output'

bootstrap-check: repo-check schema-check

repo-check:
	$(PYTHON) scripts/validation/check_repo.py

schema-check:
	@command -v $(SCHEMA_CHECK) >/dev/null 2>&1 || { printf '%s\n' 'check-jsonschema is required; see docs/building.md'; exit 1; }
	$(SCHEMA_CHECK) --schemafile schemas/configuration/v1.schema.json fixtures/configuration/valid_mempool_v1.json fixtures/configuration/valid_public_mempool_v1.json
	$(SCHEMA_CHECK) --schemafile schemas/firmware-manifest/v1.schema.json fixtures/manifest/valid_v1.json
	@for fixture in fixtures/configuration/invalid_casefolded_public_opt_in.json fixtures/configuration/invalid_embedded_credentials.json fixtures/configuration/invalid_endpoint_port.json fixtures/configuration/invalid_public_http.json fixtures/configuration/invalid_rpc_missing_config.json fixtures/configuration/invalid_static_ipv4.json fixtures/configuration/invalid_unacknowledged_public.json; do \
	  if $(SCHEMA_CHECK) --schemafile schemas/configuration/v1.schema.json "$$fixture" >/dev/null 2>&1; then \
	    printf 'schema unexpectedly accepted %s\n' "$$fixture"; exit 1; \
	  fi; \
	done
	@for fixture in fixtures/manifest/invalid_schema_version.json fixtures/manifest/invalid_project.json fixtures/manifest/invalid_hash.json fixtures/manifest/invalid_missing_signature.json fixtures/manifest/invalid_insecure_download_url.json; do \
	  if $(SCHEMA_CHECK) --schemafile schemas/firmware-manifest/v1.schema.json "$$fixture" >/dev/null 2>&1; then \
	    printf 'schema unexpectedly accepted %s\n' "$$fixture"; exit 1; \
	  fi; \
	done

format:
	@if [ -n "$(CPP_SOURCES)" ]; then $(CLANG_FORMAT) -i $(CPP_SOURCES); fi
	cd flasher && $(CARGO) $(CARGO_TOOLCHAIN) fmt --all

format-check:
	@if [ -n "$(CPP_SOURCES)" ]; then $(CLANG_FORMAT) --dry-run --Werror $(CPP_SOURCES); fi
	cd flasher && $(CARGO) $(CARGO_TOOLCHAIN) fmt --all -- --check

lint: bootstrap-check format-check
	cd flasher && $(CARGO) $(CARGO_TOOLCHAIN) clippy --workspace --all-targets --all-features --locked -- -D warnings

firmware-test:
	$(PIO) test -d firmware -e native

firmware-build:
	$(PIO) run -d firmware -e esp32dev_headless

firmware-merged:
	$(PIO) run -d firmware -e esp32dev_headless -t mergebin

host-build:
	$(CMAKE) -S firmware/host -B $(HOST_BUILD_DIR)
	$(CMAKE) --build $(HOST_BUILD_DIR)

host-test: host-build
	ctest --test-dir $(HOST_BUILD_DIR) --output-on-failure

firmware-sim: host-build
	$(SIMULATOR) --fixture fixtures/mempool-api/combined_valid.json --kind mempool --layout landscape --width 320 --height 240 --output $(HOST_BUILD_DIR)/chain-watcher.svg

verify-assets: host-build
	$(PYTHON) scripts/validation/verify_generated_assets.py --simulator $(SIMULATOR)

flasher-test:
	cd flasher && $(CARGO) $(CARGO_TOOLCHAIN) test --workspace --all-features --locked

flasher-build:
	cd flasher && $(CARGO) $(CARGO_TOOLCHAIN) build --workspace --all-features --locked

flasher-audit:
	cd flasher && $(CARGO) $(CARGO_TOOLCHAIN) deny --locked check

test: firmware-test host-test verify-assets flasher-test

check: lint test firmware-build firmware-merged flasher-build flasher-audit

clean:
	@if command -v $(PIO) >/dev/null 2>&1; then $(PIO) run -d firmware -t clean; fi
	$(CMAKE) -E remove_directory $(HOST_BUILD_DIR)
	cd flasher && $(CARGO) $(CARGO_TOOLCHAIN) clean
	$(CMAKE) -E remove_directory firmware/.generated
