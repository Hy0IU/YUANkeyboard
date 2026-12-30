APP := build/YUANkeyboard.app
AGENT := app.yuankeyboard.background.plist
BIN := $(APP)/Contents/MacOS
CFLAGS := -Os -Wall -Wextra -Werror -fblocks
FRAMEWORKS := -framework CoreFoundation -framework IOKit -framework CoreServices -framework ApplicationServices -lsqlite3
.PHONY: all app test
all: app
build:
	mkdir -p build

build/yk-core: core/*.c core/*.h | build
	clang $(CFLAGS) core/*.c $(FRAMEWORKS) -o $@

build/YUANkeyboard: ui/*.swift | build
	swiftc -Osize ui/*.swift -o $@

build/AppIcon.icns: scripts/icon.swift | build
	mkdir -p build/AppIcon.iconset
	swift scripts/icon.swift build/AppIcon.iconset
	iconutil -c icns build/AppIcon.iconset -o $@

app: build/yk-core build/YUANkeyboard build/AppIcon.icns
	mkdir -p $(BIN) $(APP)/Contents/Resources $(APP)/Contents/Library/LaunchAgents
	plutil -lint scripts/$(AGENT)
	cp scripts/$(AGENT) $(APP)/Contents/Library/LaunchAgents/
	cp scripts/Info.plist $(APP)/Contents/Info.plist
	cp build/AppIcon.icns $(APP)/Contents/Resources/
	cp build/yk-core build/YUANkeyboard $(BIN)/
	codesign --force --sign - --identifier app.yuankeyboard.core $(BIN)/yk-core
	codesign --force --sign - $(APP)
	codesign --verify --deep --strict $(APP)

build/test-power: tests/power.c core/*.c core/*.h | build
	clang $(CFLAGS) tests/power.c core/state.c core/device.c core/sidebar.c core/codex.c $(FRAMEWORKS) -o $@

test: build/yk-core build/test-power
	clang $(CFLAGS) tests/states.c core/state.c -o build/test-states
	build/test-states
	clang $(CFLAGS) tests/device-retry.c core/power.c core/state.c core/sidebar.c core/codex.c $(FRAMEWORKS) -o build/test-device-retry
	build/test-device-retry
	build/test-power
	PYTHONDONTWRITEBYTECODE=1 python3 tests/sleep.py build/yk-core
	python3 tests/service.py build/yk-core
	python3 tests/codex.py
	PYTHONDONTWRITEBYTECODE=1 python3 tests/integration.py build/yk-core
	PYTHONDONTWRITEBYTECODE=1 python3 tests/threads.py build/yk-core

build/read: em60-read.c em60-hid.h | build
	clang $(CFLAGS) em60-read.c -framework CoreFoundation -framework IOKit -o $@

.PHONY: check
check: app test
	sh tests/client.sh
	PYTHONDONTWRITEBYTECODE=1 python3 tests/login.py
	python3 tests/snapshot.py
	python3 tests/ui_preview.py
