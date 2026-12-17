export SINGLE_WIRE_DOWNLOAD ?= 1
export UNCONDITIONAL_ENTER_SINGLE_WIRE_DOWNLOAD ?= 0

include config/programmer_inflash/target.mk

# Independent OTA copy image version (metadata only).
OTA_COPY_VERSION ?= 1.0.0
KBUILD_CPPFLAGS += -DOTA_COPY_VERSION=$(OTA_COPY_VERSION)

core-y += tests/programmer_ext/ota_copy/

ifeq ($(MTEST_BUILTIN),1)
core-y += apps/mem_scan/
export MTEST_BUILTIN_OTA := 1
endif
