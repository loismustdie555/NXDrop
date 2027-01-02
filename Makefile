# NXDrop. Needs devkitPro with switch-dev, switch-sdl2, switch-sdl2_ttf, switch-sdl2_image, switch-curl, switch-zlib, switch-zstd, switch-ntfs-3g,
# switch-lwext4, and libusbhsfs (see docs/BUILDING.md).
# make: the program.  make check: the tests on the PC.  make dist: the zip for the SD card.
export DEVKITPRO ?= /opt/devkitpro
ifeq ($(wildcard $(DEVKITPRO)/libnx/switch.specs),)
$(error devkitPro was not found in $(DEVKITPRO). See README.md, "Building")
endif
VERSION := $(shell cat VERSION)
T := $(DEVKITPRO)/devkitA64/bin/aarch64-none-elf-
PKG := PKG_CONFIG_LIBDIR=$(DEVKITPRO)/portlibs/switch/lib/pkgconfig pkg-config
ARCH := -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE
SRC := $(wildcard source/*.cpp source/core/*.cpp source/mtp/*.cpp source/install/*.cpp source/saves/*.cpp source/web/*.cpp source/qr/*.c source/app/*.cpp source/ui/*.cpp source/platform/switch/*.cpp)
B := build
ifdef EMULATOR                       # for an emulator without firmware files: no USB, no system fonts, no titles
B := build-emulator
DEF := -DNXD_EMULATOR
endif
OBJ := $(patsubst source/%,$(B)/%.o,$(basename $(SRC)))
CXXFLAGS := $(ARCH) -std=gnu++20 -O2 -g -Wall -Wextra -Wno-missing-field-initializers -ffunction-sections -fdata-sections -D__SWITCH__ -DNXDROP_VERSION='"$(VERSION)"' \
	$(DEF) -Isource -isystem $(DEVKITPRO)/libnx/include -isystem $(DEVKITPRO)/portlibs/switch/include
LIBS := -lusbhsfs -lntfs-3g -llwext4 $(shell $(PKG) --static --libs SDL2_ttf SDL2_image sdl2 libcurl) -lz -lzstd -L$(DEVKITPRO)/libnx/lib -lnx -lm

all: out/NXDrop.nro
elf: $(B)/NXDrop.elf
$(B)/%.o: source/%.cpp VERSION Makefile
	@mkdir -p $(dir $@)
	$(T)g++ $(CXXFLAGS) -MMD -MP -c $< -o $@
$(B)/%.o: source/%.c Makefile
	@mkdir -p $(dir $@)
	$(T)gcc $(ARCH) -std=c11 -O2 -ffunction-sections -fdata-sections -c $< -o $@
$(B)/NXDrop.elf: $(OBJ)
	$(T)g++ -specs=$(DEVKITPRO)/libnx/switch.specs -g $(ARCH) -Wl,--gc-sections -Wl,--wrap=svcSendSyncRequest -Wl,-Map,$(B)/NXDrop.map $(OBJ) $(LIBS) -o $@
$(B)/NXDrop.nacp: VERSION Makefile
	@mkdir -p $(B)
	$(DEVKITPRO)/tools/bin/nacptool --create "NXDrop" "Loismustdie555" "$(VERSION)" $@
out/NXDrop.nro: $(B)/NXDrop.elf $(B)/NXDrop.nacp assets/icon.jpg $(shell find romfs -type f)
	@mkdir -p out
	$(DEVKITPRO)/tools/bin/elf2nro $(B)/NXDrop.elf $@ --icon=assets/icon.jpg --nacp=$(B)/NXDrop.nacp --romfsdir=romfs
check:
	$(MAKE) -C tests check
clean:
	rm -rf build build-emulator out
.PHONY: all elf check clean
-include $(OBJ:.o=.d)
