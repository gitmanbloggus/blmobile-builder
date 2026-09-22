# Balloon Linux Mobile — builder frontend.
# Reuses the downstream kernel's Kconfig tools (conf/mconf).
# device.yml stays authoritative for hardware; Kconfig selects the build.
#
# Usage (from repo root or builder/):
#   make -C builder defconfig BOARD=openmoko-neo
#   make -C builder menuconfig [KERNEL_SRC=/path/to/kernel]
#   make -C builder rootfs image
#
# Env:
#   BOARD        board codename (== board/<codename>/device.yml)
#   KERNEL_SRC   downstream kernel checkout (has scripts/kconfig/)
#   KERNEL_REF   id from toolchain/kernel-refs.yml (checkout at toolchain/src/<id>)
#   KCONFIG_CONFIG  output config (default: builder/.config)

TOP        := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/..)
BUILDER    := $(TOP)/builder
KCONFIG_CONFIG ?= $(BUILDER)/.config
export KCONFIG_CONFIG

KCONFIG_TOP := $(BUILDER)/Kconfig
DEFCONFIG_DIR := $(BUILDER)/configs

CONF  := $(BUILDER)/scripts/kconfig-find.sh conf
MCONF := $(BUILDER)/scripts/kconfig-find.sh mconf

# Generated source lists (board + package Kconfig fragments).
KCONFIG_BOARD := $(BUILDER)/Kconfig.board
KCONFIG_PKGS  := $(BUILDER)/Kconfig.pkgs

BOARD ?=
VARIANT ?=
# Variant defconfigs: configs/<board>-<variant>_defconfig (e.g. htc-dream-fluxbox).
# Falls back to configs/<board>_defconfig. device.yml/board logic always uses BOARD.
DEFCFG := $(DEFCONFIG_DIR)/$(BOARD)-$(VARIANT)_defconfig
ifeq ($(wildcard $(DEFCFG)),)
DEFCFG := $(DEFCONFIG_DIR)/$(BOARD)_defconfig
endif
KERNEL_REF ?= $(shell grep -E '^CONFIG_BL_KERNEL_REF=' $(KCONFIG_CONFIG) 2>/dev/null | cut -d'"' -f2)
export KERNEL_REF KERNEL_SRC VARIANT

.PHONY: help defconfig menuconfig oldconfig rootfs image check-board gen-kconfig-sources sdcard

help:
	@echo "Targets:"
	@echo "  defconfig BOARD=<codename> [VARIANT=<variant>]  copy configs/<board>[-<variant>]_defconfig"
	@echo "  menuconfig                  Kconfig UI (kernel mconf) on $(KCONFIG_TOP)"
	@echo "  oldconfig                   resolve deps via kernel conf"
	@echo "  rootfs image                build (reads .config + board/<b>/device.yml)"
	@echo "  sdcard DEV=/dev/sdX YES=1   partition + install to REAL card (needs root)"
	@echo "Env: KERNEL_SRC= KERNEL_REF= KCONFIG_CONFIG= VARIANT="

check-board:
	@if [ -z "$(BOARD)" ] && ! grep -q '^CONFIG_BL_BOARD=' $(KCONFIG_CONFIG) 2>/dev/null; then \
		echo "BOARD= is required (no .config yet). Try: make defconfig BOARD=openmoko-neo" >&2; exit 1; fi
	@if [ -n "$(BOARD)" ] && [ ! -f "$(TOP)/board/$(BOARD)/device.yml" ]; then \
		echo "board/$(BOARD)/device.yml not found" >&2; exit 1; fi

# Collect: board/<*>/Kconfig -> Kconfig.board, packages/*/Kconfig -> Kconfig.pkgs
gen-kconfig-sources:
	@{ echo '# GENERATED — do not edit. Run: make gen-kconfig-sources'; \
	   if [ -n "$(BOARD)" ] && [ -f "$(TOP)/board/$(BOARD)/Kconfig" ]; then \
	     echo 'source "board/$(BOARD)/Kconfig"'; \
	   else \
	     for k in $(TOP)/board/*/Kconfig; do \
	       [ -f "$$k" ] || continue; \
	       b=$$(basename $$(dirname "$$k")); \
	       echo "source \"board/$$b/Kconfig\""; \
	     done; \
	   fi; } > $(KCONFIG_BOARD)
	@{ echo '# GENERATED — do not edit.'; \
	   for k in $(TOP)/packages/*/Kconfig; do \
	     [ -f "$$k" ] || continue; \
	     p=$$(basename $$(dirname "$$k")); \
	     echo "source \"packages/$$p/Kconfig\""; \
	   done; } > $(KCONFIG_PKGS)

defconfig: gen-kconfig-sources
	@if [ -z "$(BOARD)" ]; then echo "usage: make defconfig BOARD=<codename> [VARIANT=<variant>]" >&2; exit 1; fi
	@if [ ! -f "$(DEFCFG)" ]; then echo "no $(DEFCFG)" >&2; exit 1; fi
	@if [ ! -f "$(TOP)/board/$(BOARD)/device.yml" ]; then echo "no board/$(BOARD)/device.yml" >&2; exit 1; fi
	cp "$(DEFCFG)" "$(KCONFIG_CONFIG)"
	@if $(CONF) --olddefconfig "$(KCONFIG_TOP)" 2>/dev/null || $(CONF) -o "$(KCONFIG_TOP)" 2>/dev/null; then \
		echo "validated $(KCONFIG_CONFIG) via kernel conf"; \
	else \
		echo "note: kernel conf not found (set KERNEL_SRC=); using defconfig copy as-is" >&2; \
	fi
	@echo "wrote $(KCONFIG_CONFIG) for BOARD=$(BOARD) VARIANT=$(VARIANT)"

menuconfig: gen-kconfig-sources
	@$(MCONF) "$(KCONFIG_TOP)"

oldconfig: gen-kconfig-sources
	@$(CONF) --oldconfig "$(KCONFIG_TOP)" || $(CONF) -o "$(KCONFIG_TOP)"

rootfs: check-board
	@$(BUILDER)/mkrootfs.sh

image: check-board
	@$(BUILDER)/mkimage.sh

sdcard: check-board
	@if [ -z "$(DEV)" ]; then echo "usage: make sdcard DEV=/dev/sdX YES=1" >&2; exit 1; fi
	@if [ "$(YES)" = "1" ]; then $(BUILDER)/mk-sd.sh --dev "$(DEV)" --yes; \
	else $(BUILDER)/mk-sd.sh --dev "$(DEV)"; fi
