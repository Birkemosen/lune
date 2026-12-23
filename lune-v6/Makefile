# -----------------------------------------------------------------------------
# Lune V6 firmware build (BLE BTHome sensors, ESPHome native API)
# -----------------------------------------------------------------------------
CONFIG ?= configurations/lune-v6.yaml
BUILD_NAME ?= lune-v6
ROOT_DIR ?= ..
ROOT_ABS := $(abspath $(ROOT_DIR))
DEVICE_DIR ?= lune-v6
CONFIG_PATH ?= $(ROOT_ABS)/$(DEVICE_DIR)/$(CONFIG)
# Prefer the venv's Python modules over generated console launchers. Those
# launchers embed an absolute interpreter path and can become stale after the
# workspace is moved or cloned elsewhere.
PYTHON ?= $(if $(wildcard $(ROOT_ABS)/.venv313/bin/python),$(ROOT_ABS)/.venv313/bin/python,$(if $(wildcard $(ROOT_ABS)/.venv/bin/python),$(ROOT_ABS)/.venv/bin/python,python3))
ESPHOME ?= $(PYTHON) -m esphome
PIO ?= $(PYTHON) -m platformio
PLATFORMIO_CORE_DIR ?= $(ROOT_ABS)/.cache/platformio
# ESPHome materialises generated sources next to the config file, so the
# build root for the configurations/ entrypoints lives under that directory.
BUILD_ROOT ?= $(ROOT_ABS)/$(DEVICE_DIR)/configurations/.esphome/build/$(BUILD_NAME)
PIO_BUILD_DIR ?= $(BUILD_ROOT)/.pio/build/$(BUILD_NAME)
FIRMWARE_BIN ?= $(PIO_BUILD_DIR)/firmware.bin
HOST ?=
PORT ?=
AUTO_PORT := $(strip $(shell ls /dev/cu.usbmodem* /dev/cu.usbserial* /dev/cu.SLAB_USBtoUART* /dev/cu.wchusbserial* 2>/dev/null | head -n 1))
SERIAL_PORT := $(if $(PORT),$(PORT),$(AUTO_PORT))
DASHBOARD_SRC_DIR ?= $(ROOT_ABS)/$(DEVICE_DIR)/web/dashboard-src
BINDER_SRC ?= $(ROOT_ABS)/$(DEVICE_DIR)/web/binder-src/main.js
WEB_DIR ?= $(ROOT_ABS)/$(DEVICE_DIR)/web
WEB_DIST ?= $(WEB_DIR)/ui
BINDER_OUT_FILE ?= $(WEB_DIST)/binder.js
DASHBOARD_OUT_FILE ?= $(ROOT_ABS)/$(DEVICE_DIR)/web/dashboard.js
DASHBOARD_TOOL ?= $(ROOT_ABS)/.tools/esbuild
SECRETS_LINK ?= configurations/secrets.yaml
SECRETS_TARGET ?= ../../secrets.yaml
LANG ?= en
DASHBOARD_COMPILED_LANG := $(if $(filter en da,$(LANG)),$(LANG),en)
DESIGN_DIR ?= $(firstword $(wildcard \
	$(abspath $(ROOT_ABS)/../lune-design-system) \
	$(abspath $(CURDIR)/../../lune-design-system) \
	$(abspath $(ROOT_ABS)/../lds) \
	$(abspath $(CURDIR)/../../lds) \
))
LDS_DIR ?= $(DESIGN_DIR)
LDS_CONSUMER ?= $(ROOT_ABS)
LDS_OUT ?= $(ROOT_ABS)/.cache/lds

.PHONY: help check ensure-secrets-link config compile build build-verify bump-build prepare-release release release-deploy release-firmware release-bundle upload deploy ota logs discover monitor erase erase-nvs clean dashboard dashboard-tooling dashboard-build dashboard-reference-traces dashboard-watch design-tokens design-verify test test-dashboard test-ripple test-rev31-logic test-rev33-logic test-safety-limits test-stall-model test-stroke-learning test-balance test-authority-lease test-preheat-policy test-preheat-absorb test-absorb-command test-probe-mapping test-thermal-model test-group-model test-flow-allocator test-control-summary test-hydraulic-policy test-hydraulic-diagnostics test-commissioning-schema test-request-guard test-ble-time-beacon test-settings-backup test-control-mode test-dynamic-balance test-dt-balance test-floor-response test-reopen test-problem-tracker test-loop-flow test-mutex-guards

help:
	@echo "Lune V6 ESPHome tasks"
	@echo "  make config        Validate YAML"
	@echo "  make build         Bump build number and compile (v1.0.0-N)"
	@echo "  make build-verify  Compile without touching version.yaml"
	@echo "  make release       Compile a release binary without build suffix (VERSION=v1.2.3 optional)"
	@echo "  make release-firmware  Build the public release bundle in dist/ (no WiFi secrets baked in)"
	@echo "  make deploy        Bump build + compile + upload (USB, OTA, or auto-discover)"
	@echo "  make release-deploy  Release compile + upload"
	@echo "  make ota           Upload the latest build over network (no build; run 'make build' first)"
	@echo "  make logs          Stream logs (auto-discover if HOST unset)"
	@echo "  make discover      Scan network and list found devices"
	@echo "  make monitor       Open serial monitor on PORT"
	@echo "  make erase         Erase flash on PORT"
	@echo "  make erase-nvs     Erase NVS partition only (clears calibration data)"
	@echo "  make test          Run all host unit tests"
	@echo "  make test-ripple   Run ripple-counter unit tests (5 rates × 5 cases)"
	@echo "  make test-rev31-logic  Run Rev 3.1 one-hot and endpoint-evidence tests"
	@echo "  make test-rev33-logic  Run Rev 3.3 decoder/tacho + endpoint_logic tests"
	@echo "  make test-safety-limits Run runtime-ceiling + current-cap-ladder tests"
	@echo "  make test-stall-model  Replay measured motor traces against the stall model"
	@echo "  make test-balance  Run adaptive-balancing step-math unit tests"
	@echo ""
	@echo "Examples:"
	@echo "  make build"
	@echo "  make deploy"
	@echo "  make deploy PORT=/dev/cu.usbmodemXXXX"
	@echo "  make deploy HOST=192.168.x.x"
	@echo "  make release"
	@echo "  make release VERSION=v1.1.0"
	@echo "  make release-deploy HOST=192.168.x.x"
	@echo "  make monitor PORT=/dev/cu.usbmodemXXXX"
	@echo "  make erase PORT=/dev/cu.usbmodemXXXX"
	@echo "  make ota HOST=192.168.x.x"
	@echo "  make ota HOST=lune-v6-a1b2c3.local"
	@echo "  make discover"

ensure-secrets-link:
	@if [ -e "$(ROOT_ABS)/secrets.yaml" ]; then \
		if [ ! -e "$(SECRETS_LINK)" ] || [ -L "$(SECRETS_LINK)" ]; then \
			ln -sfn "$(SECRETS_TARGET)" "$(SECRETS_LINK)"; \
		fi; \
	fi

check: ensure-secrets-link
	@$(ESPHOME) version >/dev/null 2>&1 || { \
		echo "ESPHome CLI not found."; \
		echo "Create root .venv and install: python3 -m venv .venv && ./.venv/bin/pip install esphome"; \
		exit 1; \
	}
	@$(PIO) --version >/dev/null 2>&1 || { \
		echo "PlatformIO CLI not found."; \
		echo "Install in venv: ./.venv313/bin/pip install platformio"; \
		exit 1; \
	}

config: check
	cd $(ROOT_ABS) && $(ESPHOME) config $(CONFIG_PATH)

VERSION_YAML := $(ROOT_ABS)/$(DEVICE_DIR)/version.yaml
STAMP_VERSION := $(PYTHON) $(ROOT_ABS)/$(DEVICE_DIR)/stamp_version.py $(VERSION_YAML)

compile: check dashboard-build
	cd $(ROOT_ABS) && $(ESPHOME) compile --only-generate $(CONFIG_PATH)
	perl -0pi -e 's/" ".join\(cmd\)/" ".join(map(str, cmd))/g' $(BUILD_ROOT)/post_build.py
	PLATFORMIO_CORE_DIR=$(PLATFORMIO_CORE_DIR) $(PIO) run -d $(BUILD_ROOT)

build: check
	$(MAKE) bump-build
	$(MAKE) compile

build-verify: check
	$(MAKE) compile

# Development builds append -N (v1.0.0-1, v1.0.0-2, …).
bump-build:
	@$(STAMP_VERSION) bump

prepare-release:
	@$(STAMP_VERSION) release $(VERSION)

release: check
	$(MAKE) prepare-release
	$(MAKE) compile

release-deploy: check
	$(MAKE) prepare-release
	$(MAKE) compile
	$(MAKE) upload

# =============================================================================
# Public release bundle (GitHub Releases + ESP-Web-Tools)
# =============================================================================
# Built from the release entrypoint, which carries no station credentials, so
# the published images never overwrite a user's provisioned WiFi.
RELEASE_CONFIG ?= configurations/lune-v6-release.yaml
DIST_DIR ?= $(ROOT_ABS)/$(DEVICE_DIR)/dist
MANIFEST_SCRIPT := $(ROOT_ABS)/$(DEVICE_DIR)/scripts/generate_manifest.py
# Recursive assignment: version.yaml is read after prepare-release stamps it.
RELEASE_VERSION = $(shell sed -n 's/^[[:space:]]*firmware_version:[[:space:]]*"\([^"]*\)".*/\1/p' $(VERSION_YAML))

release-firmware: check
	$(MAKE) release CONFIG=$(RELEASE_CONFIG) VERSION=$(VERSION)
	$(MAKE) release-bundle CONFIG=$(RELEASE_CONFIG)

release-bundle:
	@mkdir -p $(DIST_DIR)
	cp $(PIO_BUILD_DIR)/firmware.ota.bin $(DIST_DIR)/$(BUILD_NAME)-$(RELEASE_VERSION).ota.bin
	cp $(PIO_BUILD_DIR)/firmware.factory.bin $(DIST_DIR)/$(BUILD_NAME)-$(RELEASE_VERSION).factory.bin
	$(PYTHON) $(MANIFEST_SCRIPT) \
		--version $(RELEASE_VERSION) \
		--ota-bin $(DIST_DIR)/$(BUILD_NAME)-$(RELEASE_VERSION).ota.bin \
		--output $(DIST_DIR)/manifest-$(BUILD_NAME).json
	@echo "Release artifacts in $(DIST_DIR)"

deploy: check
	$(MAKE) build
	$(MAKE) upload

upload:
	@if [ -n "$(PORT)" ]; then \
		echo "Flashing via serial port: $(PORT)"; \
		PLATFORMIO_CORE_DIR=$(PLATFORMIO_CORE_DIR) $(PIO) run -d $(BUILD_ROOT) -t upload --upload-port $(PORT); \
	elif [ -n "$(HOST)" ]; then \
		$(ESPHOME) upload $(CONFIG) --file $(FIRMWARE_BIN) --device $(HOST); \
	elif [ -n "$(AUTO_PORT)" ]; then \
		echo "Auto-detected serial port: $(AUTO_PORT)"; \
		PLATFORMIO_CORE_DIR=$(PLATFORMIO_CORE_DIR) $(PIO) run -d $(BUILD_ROOT) -t upload --upload-port $(AUTO_PORT); \
	else \
		echo "No serial port detected. Scanning for Lune V6 devices (3s)..."; \
		hosts=$$($(PYTHON) discover_devices.py 2>/dev/null); \
		if [ -z "$$hosts" ]; then echo "No Lune V6 devices found. Use PORT=/dev/cu.usbmodemXXXX or HOST=lune-v6-XXXXXX.local (current internal hostname pattern)"; exit 1; fi; \
		count=$$(echo "$$hosts" | wc -l | tr -d ' '); \
		echo "Found devices:"; \
		i=1; for h in $$hosts; do printf "  %d) %s\n" $$i $$h; i=$$((i+1)); done; \
		printf "Select device [1-$$count]: "; \
		read choice < /dev/tty; \
		selected=$$(echo "$$hosts" | sed -n "$${choice}p"); \
		[ -z "$$selected" ] && { echo "Invalid selection"; exit 1; }; \
		$(ESPHOME) upload $(CONFIG) --file $(FIRMWARE_BIN) --device $$selected; \
	fi

# =============================================================================
# Host unit tests (no ESP-IDF, runs on macOS/Linux with clang++)
# =============================================================================
RIPPLE_CXX      ?= clang++
RIPPLE_CXXFLAGS  = -std=c++17 -O2 -Wall -Wextra -Wno-unused-parameter \
                   -I components/lv6_valve_controller
RIPPLE_SRCS      = components/lv6_valve_controller/ripple_counter.cpp \
                   test/ripple_counter/test_ripple_counter.cpp
RIPPLE_OUT       = /tmp/test_ripple_counter
REV31_LOGIC_SRCS = test/rev31_logic/test_rev31_logic.cpp
REV31_LOGIC_OUT  = /tmp/test_lv6_rev31_logic
REV33_LOGIC_SRCS = test/rev33_logic/test_rev33_logic.cpp
REV33_LOGIC_OUT  = /tmp/test_lv6_rev33_logic
SAFETY_LIMITS_SRCS = test/safety_limits/test_safety_limits.cpp
SAFETY_LIMITS_OUT  = /tmp/test_lv6_safety_limits
STALL_MODEL_SRCS = test/stall_model/test_stall_model.cpp
STROKE_LEARNING_SRCS = test/stroke_learning/test_stroke_learning.cpp
STROKE_LEARNING_OUT  = /tmp/test_lv6_stroke_learning
STALL_MODEL_OUT  = /tmp/test_lv6_stall_model

test-ripple:
	$(RIPPLE_CXX) $(RIPPLE_CXXFLAGS) $(RIPPLE_SRCS) -o $(RIPPLE_OUT) -lm
	$(RIPPLE_OUT)

test-rev31-logic:
	$(RIPPLE_CXX) $(RIPPLE_CXXFLAGS) $(REV31_LOGIC_SRCS) -o $(REV31_LOGIC_OUT)
	$(REV31_LOGIC_OUT)

test-rev33-logic:
	$(RIPPLE_CXX) $(RIPPLE_CXXFLAGS) $(REV33_LOGIC_SRCS) -o $(REV33_LOGIC_OUT)
	$(REV33_LOGIC_OUT)

test-safety-limits:
	$(RIPPLE_CXX) $(RIPPLE_CXXFLAGS) $(SAFETY_LIMITS_SRCS) -o $(SAFETY_LIMITS_OUT)
	$(SAFETY_LIMITS_OUT)

# Replays the two measured Motor Lab fixtures in test/fixtures/, so the trace
# analysis behind the endstop thresholds is reproducible in CI.
test-stroke-learning:
	$(RIPPLE_CXX) $(RIPPLE_CXXFLAGS) $(STROKE_LEARNING_SRCS) -o $(STROKE_LEARNING_OUT)
	$(STROKE_LEARNING_OUT) test/fixtures

test-stall-model:
	$(RIPPLE_CXX) $(RIPPLE_CXXFLAGS) -I components/lv6_config_store $(STALL_MODEL_SRCS) -o $(STALL_MODEL_OUT)
	$(STALL_MODEL_OUT) test/fixtures

BALANCE_SRCS = test/adaptive_balance/test_adaptive_balance.cpp
BALANCE_OUT  = /tmp/test_adaptive_balance
AUTHORITY_LEASE_SRCS = test/authority_lease/test_authority_lease.cpp
AUTHORITY_LEASE_OUT  = /tmp/test_lv6_authority_lease
PREHEAT_POLICY_SRCS = test/preheat_policy/test_preheat_policy.cpp
PREHEAT_POLICY_OUT  = /tmp/test_lv6_preheat_policy
PREHEAT_ABSORB_SRCS = test/preheat_absorb/test_preheat_absorb.cpp
PREHEAT_ABSORB_OUT  = /tmp/test_lv6_preheat_absorb
ABSORB_COMMAND_SRCS = test/absorb_command/test_absorb_command.cpp
ABSORB_COMMAND_OUT  = /tmp/test_lv6_absorb_command
THERMAL_MODEL_SRCS = test/thermal_model/test_thermal_model.cpp
THERMAL_MODEL_OUT  = /tmp/test_lv6_thermal_model
GROUP_MODEL_SRCS = test/group_model/test_group_model.cpp
GROUP_MODEL_OUT  = /tmp/test_lv6_group_model
PROBE_MAPPING_SRCS = test/probe_mapping/test_probe_mapping.cpp
PROBE_MAPPING_OUT  = /tmp/test_lv6_probe_mapping
FLOW_ALLOCATOR_SRCS = test/flow_allocator/test_flow_allocator.cpp
FLOW_ALLOCATOR_OUT  = /tmp/test_lv6_flow_allocator
HYDRAULIC_POLICY_SRCS = test/hydraulic_policy/test_hydraulic_policy.cpp
HYDRAULIC_POLICY_OUT  = /tmp/test_lv6_hydraulic_policy
HYDRAULIC_DIAGNOSTICS_SRCS = test/hydraulic_diagnostics/test_hydraulic_diagnostics.cpp
HYDRAULIC_DIAGNOSTICS_OUT  = /tmp/test_lv6_hydraulic_diagnostics
REQUEST_GUARD_SRCS = test/request_guard/test_request_guard.cpp
REQUEST_GUARD_OUT  = /tmp/test_lv6_request_guard
BLE_TIME_BEACON_SRCS = test/ble_time_beacon/test_ble_time_beacon.cpp
BLE_TIME_BEACON_OUT  = /tmp/test_lv6_ble_time_beacon
SETTINGS_BACKUP_SRCS = test/settings_backup/test_settings_backup.cpp components/lv6_dashboard/settings_backup.cpp
SETTINGS_BACKUP_OUT  = /tmp/test_lv6_settings_backup
DYNAMIC_BALANCE_SRCS = test/dynamic_balance/test_dynamic_balance.cpp
DYNAMIC_BALANCE_OUT  = /tmp/test_lv6_dynamic_balance
DT_BALANCE_SRCS = test/dt_balance/test_dt_balance.cpp
DT_BALANCE_OUT  = /tmp/test_lv6_dt_balance
FLOOR_RESPONSE_SRCS = test/floor_response/test_floor_response.cpp
FLOOR_RESPONSE_OUT  = /tmp/test_lv6_floor_response
CONTROL_MODE_SRCS = test/control_mode/test_control_mode_policy.cpp
CONTROL_MODE_OUT  = /tmp/test_lv6_control_mode
REOPEN_SRCS = test/reopen/test_reopen_policy.cpp
REOPEN_OUT  = /tmp/test_lv6_reopen
PROBLEM_TRACKER_SRCS = test/problem_tracker/test_problem_tracker.cpp
PROBLEM_TRACKER_OUT  = /tmp/test_lv6_problem_tracker
LOOP_FLOW_SRCS = test/loop_flow/test_loop_flow.cpp
LOOP_FLOW_OUT  = /tmp/test_lv6_loop_flow

test-loop-flow:
	$(RIPPLE_CXX) -std=c++17 -O2 -Wall -Wextra -I components/lv6_zone_controller $(LOOP_FLOW_SRCS) -o $(LOOP_FLOW_OUT) -lm
	$(LOOP_FLOW_OUT)

test-balance:
	$(RIPPLE_CXX) -std=c++17 -O2 -Wall -Wextra -I components/lv6_zone_controller $(BALANCE_SRCS) -o $(BALANCE_OUT) -lm
	$(BALANCE_OUT)

test-authority-lease:
	$(RIPPLE_CXX) -std=c++17 -O2 -Wall -Wextra -I components/lv6_dashboard $(AUTHORITY_LEASE_SRCS) -o $(AUTHORITY_LEASE_OUT)
	$(AUTHORITY_LEASE_OUT)

test-preheat-policy:
	$(RIPPLE_CXX) -std=c++17 -O2 -Wall -Wextra -I components/lv6_zone_controller $(PREHEAT_POLICY_SRCS) -o $(PREHEAT_POLICY_OUT)
	$(PREHEAT_POLICY_OUT)

test-preheat-absorb:
	$(RIPPLE_CXX) -std=c++17 -O2 -Wall -Wextra -I components/lv6_zone_controller $(PREHEAT_ABSORB_SRCS) -o $(PREHEAT_ABSORB_OUT)
	$(PREHEAT_ABSORB_OUT)

test-absorb-command:
	$(RIPPLE_CXX) -std=c++17 -O2 -Wall -Wextra -I components/lv6_zone_controller $(ABSORB_COMMAND_SRCS) -o $(ABSORB_COMMAND_OUT)
	$(ABSORB_COMMAND_OUT)

test-probe-mapping:
	$(RIPPLE_CXX) -std=c++17 -O2 -Wall -Wextra -I components/lv6_zone_controller -I components/lv6_config_store $(PROBE_MAPPING_SRCS) -o $(PROBE_MAPPING_OUT)
	$(PROBE_MAPPING_OUT)

test-thermal-model:
	$(RIPPLE_CXX) -std=c++17 -O2 -Wall -Wextra -I components/lv6_zone_controller -I components/lv6_config_store $(THERMAL_MODEL_SRCS) -o $(THERMAL_MODEL_OUT) -lm
	$(THERMAL_MODEL_OUT)

test-group-model:
	$(RIPPLE_CXX) -std=c++17 -O2 -Wall -Wextra -I components/lv6_config_store $(GROUP_MODEL_SRCS) -o $(GROUP_MODEL_OUT)
	$(GROUP_MODEL_OUT)

test-control-summary:
	$(RIPPLE_CXX) -std=c++17 -O2 -Wall -Wextra -I components/lv6_dashboard test/control_summary/test_control_summary.cpp -o /tmp/test_lv6_control_summary -lm
	/tmp/test_lv6_control_summary

test-flow-allocator:
	$(RIPPLE_CXX) -std=c++17 -O2 -Wall -Wextra -I components/lv6_zone_controller $(FLOW_ALLOCATOR_SRCS) -o $(FLOW_ALLOCATOR_OUT) -lm
	$(FLOW_ALLOCATOR_OUT)

test-hydraulic-policy:
	$(RIPPLE_CXX) -std=c++17 -O2 -Wall -Wextra -I components/lv6_zone_controller $(HYDRAULIC_POLICY_SRCS) -o $(HYDRAULIC_POLICY_OUT)
	$(HYDRAULIC_POLICY_OUT)

test-hydraulic-diagnostics:
	$(RIPPLE_CXX) -std=c++17 -O2 -Wall -Wextra -I components/lv6_zone_controller $(HYDRAULIC_DIAGNOSTICS_SRCS) -o $(HYDRAULIC_DIAGNOSTICS_OUT)
	$(HYDRAULIC_DIAGNOSTICS_OUT)

test-commissioning-schema:
	sh test/commissioning/test_persistence_schema.sh

test-request-guard:
	$(RIPPLE_CXX) -std=c++17 -O2 -Wall -Wextra -I components/lv6_dashboard $(REQUEST_GUARD_SRCS) -o $(REQUEST_GUARD_OUT)
	$(REQUEST_GUARD_OUT)

test-ble-time-beacon:
	$(RIPPLE_CXX) -std=c++17 -O2 -Wall -Wextra -I components/lv6_ble_time_beacon $(BLE_TIME_BEACON_SRCS) -o $(BLE_TIME_BEACON_OUT)
	$(BLE_TIME_BEACON_OUT)

test-settings-backup:
	$(RIPPLE_CXX) -std=c++17 -O2 -Wall -Wextra -I components/lv6_dashboard -I components/lv6_config_store $(SETTINGS_BACKUP_SRCS) -o $(SETTINGS_BACKUP_OUT) -lm
	$(SETTINGS_BACKUP_OUT)

test-control-mode:
	$(RIPPLE_CXX) -std=c++17 -O2 -Wall -Wextra -I components/lv6_zone_controller -I components/lv6_config_store $(CONTROL_MODE_SRCS) -o $(CONTROL_MODE_OUT) -lm
	$(CONTROL_MODE_OUT)

test-dynamic-balance:
	$(RIPPLE_CXX) -std=c++17 -O2 -Wall -Wextra -I components/lv6_zone_controller $(DYNAMIC_BALANCE_SRCS) -o $(DYNAMIC_BALANCE_OUT) -lm
	$(DYNAMIC_BALANCE_OUT)

test-dt-balance:
	$(RIPPLE_CXX) -std=c++17 -O2 -Wall -Wextra -I components/lv6_zone_controller $(DT_BALANCE_SRCS) -o $(DT_BALANCE_OUT) -lm
	$(DT_BALANCE_OUT)

test-floor-response:
	$(RIPPLE_CXX) -std=c++17 -O2 -Wall -Wextra -I components/lv6_zone_controller $(FLOOR_RESPONSE_SRCS) -o $(FLOOR_RESPONSE_OUT) -lm
	$(FLOOR_RESPONSE_OUT)

test-reopen:
	$(RIPPLE_CXX) -std=c++17 -O2 -Wall -Wextra -I components/lv6_zone_controller -I components/lv6_config_store $(REOPEN_SRCS) -o $(REOPEN_OUT) -lm
	$(REOPEN_OUT)

test-problem-tracker:
	$(RIPPLE_CXX) -std=c++17 -O2 -Wall -Wextra -I components/lv6_problems $(PROBLEM_TRACKER_SRCS) -o $(PROBLEM_TRACKER_OUT)
	$(PROBLEM_TRACKER_OUT)

test-dashboard:
	sh test/dashboard/test_dashboard.sh

test-mutex-guards:
	$(PYTHON) -I test/mutex_guards/test_mutex_guards.py

test: design-verify test-dashboard test-ripple test-rev31-logic test-rev33-logic test-safety-limits test-stall-model test-stroke-learning test-balance test-authority-lease test-preheat-policy test-preheat-absorb test-absorb-command test-probe-mapping test-thermal-model test-group-model test-flow-allocator test-control-summary test-hydraulic-policy test-hydraulic-diagnostics test-commissioning-schema test-request-guard test-ble-time-beacon test-settings-backup test-control-mode test-dynamic-balance test-dt-balance test-floor-response test-reopen test-problem-tracker test-loop-flow test-mutex-guards

# Installs the LATEST build only — no bump, no compile — so one build can be
# rolled out to several devices. Build first with `make build` (or `make compile`).
ota: check
	@if [ ! -f "$(FIRMWARE_BIN)" ]; then \
		echo "No firmware build found at $(FIRMWARE_BIN). Run 'make build' first."; exit 1; \
	fi
	@echo "Installing $$(grep -E '^[[:space:]]*firmware_version:' version.yaml | sed -E 's/.*"(.*)".*/\1/')$$(grep -E '^[[:space:]]*firmware_suffix:' version.yaml | sed -E 's/.*"(.*)".*/\1/') (built $$(date -r "$(FIRMWARE_BIN)" '+%Y-%m-%d %H:%M'))"
	@if [ -z "$(HOST)" ]; then \
		echo "Scanning for Lune V6 devices (3s)..."; \
		hosts=$$($(PYTHON) discover_devices.py 2>/dev/null); \
		if [ -z "$$hosts" ]; then echo "No Lune V6 devices found. Use: make ota HOST=lune-v6-XXXXXX.local (current internal hostname pattern)"; exit 1; fi; \
		count=$$(echo "$$hosts" | wc -l | tr -d ' '); \
		echo "Found devices:"; \
		i=1; for h in $$hosts; do printf "  %d) %s\n" $$i $$h; i=$$((i+1)); done; \
		printf "Select device [1-$$count]: "; \
		read choice < /dev/tty; \
		selected=$$(echo "$$hosts" | sed -n "$${choice}p"); \
		[ -z "$$selected" ] && { echo "Invalid selection"; exit 1; }; \
		$(ESPHOME) upload $(CONFIG) --file $(FIRMWARE_BIN) --device $$selected; \
	else \
		$(ESPHOME) upload $(CONFIG) --file $(FIRMWARE_BIN) --device $(HOST); \
	fi

logs: check
	@if [ -z "$(HOST)" ]; then \
		echo "Scanning for Lune V6 devices (3s)..."; \
		hosts=$$($(PYTHON) discover_devices.py 2>/dev/null); \
		if [ -z "$$hosts" ]; then echo "No Lune V6 devices found. Use: make logs HOST=lune-v6-XXXXXX.local (current internal hostname pattern)"; exit 1; fi; \
		count=$$(echo "$$hosts" | wc -l | tr -d ' '); \
		echo "Found devices:"; \
		i=1; for h in $$hosts; do printf "  %d) %s\n" $$i $$h; i=$$((i+1)); done; \
		printf "Select device [1-$$count]: "; \
		read choice < /dev/tty; \
		selected=$$(echo "$$hosts" | sed -n "$${choice}p"); \
		[ -z "$$selected" ] && { echo "Invalid selection"; exit 1; }; \
		$(ESPHOME) logs $(CONFIG) --device $$selected; \
	else \
		$(ESPHOME) logs $(CONFIG) --device $(HOST); \
	fi

discover: check
	@echo "Scanning for Lune V6 devices (5s)..."
	@$(PYTHON) discover_devices.py 2>/dev/null || echo "(no devices found)"

monitor: check
	@if [ -z "$(SERIAL_PORT)" ]; then \
		echo "No serial port detected. Use PORT=/dev/cu.usbmodemXXXX"; \
		exit 1; \
	fi
	@echo "Using serial port: $(SERIAL_PORT)"
	PLATFORMIO_CORE_DIR=$(PLATFORMIO_CORE_DIR) $(PIO) device monitor --port $(SERIAL_PORT)

erase: check
	@if [ -z "$(SERIAL_PORT)" ]; then \
		echo "No serial port detected. Use PORT=/dev/cu.usbmodemXXXX"; \
		exit 1; \
	fi
	@echo "Using serial port: $(SERIAL_PORT)"
	PLATFORMIO_CORE_DIR=$(PLATFORMIO_CORE_DIR) $(PIO) run -d $(BUILD_ROOT) -t erase --upload-port $(SERIAL_PORT)

erase-nvs: check
	@if [ -z "$(SERIAL_PORT)" ]; then \
		echo "No serial port detected. Use PORT=/dev/cu.usbmodemXXXX"; \
		exit 1; \
	fi
	@# ESPHome 8MB dual-OTA layout (see packages/board/esp32-s3.yaml flash_size):
	@# otadata@0x9000, app0@0x10000 (0x3C0000), app1@0x3D0000 (0x3C0000),
	@# nvs@0x790000 (0x70000). The old 0x9000/0x6000 erase hit otadata, not NVS.
	@echo "Erasing lv6 NVS partition on $(SERIAL_PORT) at 0x790000 (size 0x70000)..."
	$(PYTHON) -m esptool --port $(SERIAL_PORT) erase_region 0x790000 0x70000
	@echo "NVS erased. Zone settings and calibration cleared — device will use defaults."

clean:
	rm -rf configurations/.esphome/build
	rm -rf $(DIST_DIR)

# Dashboard build tasks
dashboard: check
	# Check if esbuild is available, if not, download it (silent unless error)
	@command -v $(DASHBOARD_TOOL) >/dev/null 2>&1 || $(MAKE) dashboard-tooling
	$(MAKE) dashboard-build

dashboard-tooling:
	# Download esbuild if not present into root .tools/esbuild
	mkdir -p $(ROOT_DIR)/.tools
	cd $(ROOT_DIR)/.tools && curl -fsSL https://esbuild.github.io/dl/latest | sh

design-tokens:
	@if [ ! -f "$(LDS_DIR)/tools/lds_build.py" ]; then \
	  echo "Lune Design System checkout not found at $(LDS_DIR)"; \
	  exit 1; \
	fi
	mkdir -p $(WEB_DIST) $(LDS_OUT)
	@# Build into this repo (--out), never into the design-system checkout's tracked dist/.
	$(PYTHON) $(LDS_DIR)/tools/lds_build.py $(LDS_DIR)/config/v6.json --out $(LDS_OUT)
	cp $(LDS_OUT)/v6/lune-ui.css $(WEB_DIST)/lune-ui.css

design-verify:
	@if [ ! -f "$(LDS_DIR)/tools/lds_build.py" ]; then \
	  echo "WARNING: Lune Design System checkout not found at $(LDS_DIR), skipping"; \
	  exit 0; \
	fi
	$(PYTHON) $(LDS_DIR)/tools/lds_build.py --check

dashboard-reference-traces:
	sh $(ROOT_ABS)/$(DEVICE_DIR)/scripts/gen-reference-traces.sh > $(DASHBOARD_SRC_DIR)/utils/motor-reference-traces.js

dashboard-build: design-tokens
	@command -v $(DASHBOARD_TOOL) >/dev/null 2>&1 || $(MAKE) dashboard-tooling
	mkdir -p $(WEB_DIST)
	$(PYTHON) $(WEB_DIR)/build_ui.py --out $(WEB_DIST) --css $(WEB_DIST)/lune-ui.css --langs en,da --preview
	$(DASHBOARD_TOOL) $(BINDER_SRC) \
	--bundle \
	--minify \
	--tree-shaking=true \
	--format=iife \
	--target=es2018 \
	--platform=browser \
	--loader:.css=text \
	--define:DEBUG=false \
	--define:LV6_DASHBOARD_LANG=\"$(DASHBOARD_COMPILED_LANG)\" \
	--alias:lds-forms=$(LDS_DIR)/js/lune-forms.js \
	--outfile=$(BINDER_OUT_FILE)
	@# Keep legacy path so firmware YAML that still points at dashboard.js builds
	cp $(BINDER_OUT_FILE) $(DASHBOARD_OUT_FILE)
	@echo "binder.js: $$(wc -c < $(BINDER_OUT_FILE) | tr -d ' ') bytes raw, $$(gzip -9 -c $(BINDER_OUT_FILE) | wc -c | tr -d ' ') bytes gzipped"
	@echo "ui flash: $$(wc -c < $(WEB_DIST)/lune-ui.css.gz | tr -d ' ') css.gz + $$(wc -c < $(WEB_DIST)/en/index.html.gz | tr -d ' ') en + $$(wc -c < $(WEB_DIST)/da/index.html.gz | tr -d ' ') da"

dashboard-watch:
	@echo "Watching dashboard source for changes... press (ctrl+c to stop)"
	@fswatch -r -o $(WEB_DIR)/binder-src $(WEB_DIR)/build_ui.py $(WEB_DIR)/i18n $(DASHBOARD_SRC_DIR) | \
    while read; do \
        echo "Rebuilding dashboard..."; \
        if ! $(MAKE) dashboard --no-print-directory; then \
            echo "Dashboard build failed!"; \
        fi; \
    done
