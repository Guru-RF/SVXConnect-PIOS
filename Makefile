# SVXConnect-PIOS — a GTK3 desktop client for SvxLink reflectors on the Pi.
# SPDX-License-Identifier: MIT
#
# It links the SVXConnect-CLI *core* (config, PKI, reflector, audio, talkgroup
# manager, control FIFO) and replaces the ncurses front end with GTK3. The core
# lives at $(CLI_DIR): the git submodule in a release checkout, or a sibling
# working tree during development —
#
#   make CLI_DIR=../SVXConnect-CLI
#
#   make                 build build/svxconnect-gui
#   make run             build and run it
#   make install         install to $(PREFIX)/bin
#   make clean

CC       ?= cc
CFLAGS   ?= -O2 -g -Wall -Wextra -Wno-unused-parameter -std=gnu11
CPPFLAGS ?=
LDFLAGS  ?=

CLI_DIR     ?= third_party/svxconnect-cli
CLI_SRC_DIR := $(CLI_DIR)/src

BUILD  := build
PREFIX ?= /usr/local
BINDIR ?= $(PREFIX)/bin
BIN    := svxconnect-gui

UNAME_S := $(shell uname -s)

# The core: every CLI source except its own entry point (main.c) and the
# ncurses front end (ui/ui.c). The .m files are macOS-only and are not matched.
CORE_SRC := $(shell find $(CLI_SRC_DIR) -name '*.c' ! -name 'main.c' ! -path '*/ui/ui.c' 2>/dev/null | sort)
GUI_SRC  := $(sort $(wildcard src/gui/*.c))

CORE_OBJ := $(patsubst $(CLI_DIR)/%.c,$(BUILD)/cli/%.o,$(CORE_SRC))
GUI_OBJ  := $(patsubst %.c,$(BUILD)/%.o,$(GUI_SRC))
OBJ := $(CORE_OBJ) $(GUI_OBJ)
DEP := $(OBJ:.o=.d)

# `override` so `make CFLAGS=...` cannot drop the include paths (same reasoning
# as the CLI Makefile).
override CPPFLAGS += -I$(CLI_SRC_DIR) -I$(CLI_DIR)/third_party -Isrc/gui
override CFLAGS   += -Wno-format-truncation

# So the binary can load its own window icon directly (in addition to the
# themed name), which is robust before the icon cache has been refreshed.
ICONS := $(PREFIX)/share/icons/hicolor
override CPPFLAGS += -DSVX_ICON_FILE=\"$(ICONS)/512x512/apps/svxconnect.png\"

# ------------------------------------------------------------- pkg-config
pc = $(shell pkg-config --$(2) $(1) 2>/dev/null)

GTK_CFLAGS  := $(call pc,gtk+-3.0,cflags)
GTK_LIBS    := $(call pc,gtk+-3.0,libs)
ifeq ($(strip $(GTK_LIBS)),)
    $(error gtk+-3.0 not found — install libgtk-3-dev (Debian/Pi OS) or gtk+3 (brew))
endif

OPUS_CFLAGS := $(call pc,opus,cflags)
OPUS_LIBS   := $(call pc,opus,libs)
ifeq ($(strip $(OPUS_LIBS)),)
    OPUS_LIBS := -lopus
endif
override CPPFLAGS += $(GTK_CFLAGS) $(OPUS_CFLAGS)

# ---------------------------------------------------------------- platform
ifeq ($(UNAME_S),Darwin)
    BREW_PREFIX := $(shell brew --prefix 2>/dev/null)
    ifeq ($(BREW_PREFIX),)
        BREW_PREFIX := /opt/homebrew
    endif
    OPENSSL_PREFIX ?= $(BREW_PREFIX)/opt/openssl@3
    override CPPFLAGS += -I$(BREW_PREFIX)/include -I$(OPENSSL_PREFIX)/include
    override LDFLAGS  += -L$(BREW_PREFIX)/lib     -L$(OPENSSL_PREFIX)/lib
    PLATFORM_LIBS := -framework CoreFoundation -framework CoreAudio \
                     -framework AudioUnit -framework AudioToolbox \
                     -framework AVFoundation -framework Foundation
else
    # miniaudio dlopen()s libasound.so.2 / libpulse.so.0 at runtime.
    PLATFORM_LIBS := -lpthread -ldl
    override CPPFLAGS += -D_GNU_SOURCE
endif

LDLIBS := -lssl -lcrypto -lresolv $(OPUS_LIBS) $(GTK_LIBS) -lm $(PLATFORM_LIBS)

# ---------------------------------------------------------------- targets
.PHONY: all clean install run check-core panel install-panel
all: check-core $(BUILD)/$(BIN)

# The wf-panel-pi widget builds separately (C++/gtkmm, needs wf-panel-pi-dev).
panel:
	$(MAKE) -C panel
install-panel:
	$(MAKE) -C panel install

check-core:
	@test -f $(CLI_SRC_DIR)/app.c || { \
	  echo "error: SVXConnect-CLI core not found at $(CLI_SRC_DIR)"; \
	  echo "       run 'git submodule update --init' or 'make CLI_DIR=../SVXConnect-CLI'"; \
	  exit 1; }

$(BUILD)/$(BIN): $(OBJ)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^ $(LDLIBS)

$(BUILD)/cli/%.o: $(CLI_DIR)/%.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(CPPFLAGS) -MMD -MP -c -o $@ $<

$(BUILD)/%.o: %.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(CPPFLAGS) -MMD -MP -c -o $@ $<

# miniaudio is a ~95k-line vendored header; relax warnings for that TU only.
$(BUILD)/cli/src/audio/dev_miniaudio.o: CFLAGS += -Wno-unused-function -Wno-unused-variable \
                                                  -Wno-sign-compare -Wno-unused-but-set-variable

run: all
	$(BUILD)/$(BIN)

install: $(BUILD)/$(BIN)
	install -d $(DESTDIR)$(BINDIR)
	install -m 0755 $(BUILD)/$(BIN) $(DESTDIR)$(BINDIR)
	install -d $(DESTDIR)$(PREFIX)/share/applications
	install -m 0644 data/svxconnect-gui.desktop $(DESTDIR)$(PREFIX)/share/applications 2>/dev/null || true
	# ---- app icon: pre-rendered sizes, no tooling needed ----
	@for s in 16 24 32 48 64 128 256 512; do \
	  install -d $(DESTDIR)$(ICONS)/$${s}x$${s}/apps && \
	  install -m 0644 data/hicolor/$${s}x$${s}/apps/svxconnect.png $(DESTDIR)$(ICONS)/$${s}x$${s}/apps/svxconnect.png; \
	done
	-gtk-update-icon-cache -f -t $(DESTDIR)$(ICONS) 2>/dev/null || true
	@echo "Installed: $(BIN) -> $(DESTDIR)$(BINDIR)"

clean:
	rm -rf $(BUILD)

-include $(DEP)
