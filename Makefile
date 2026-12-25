# ToeJam & Earl - true native source port
# Native 64-bit C11 SDL3 frontend + host-compiled decompiled game code in a
# bundled 32-bit helper process (the decompiled ABI uses 4-byte pointers/longs).

CC ?= gcc
BUILD_DIR := build
OBJ_DIR := $(BUILD_DIR)/obj
DECOMP_DIR ?= ../toejam-earl-decomp
BIN := $(BUILD_DIR)/tje_recompiled
LIB32_DIR := $(BUILD_DIR)/lib32
LIB64_DIR := $(BUILD_DIR)/lib64
HELPER := $(LIB32_DIR)/tje_core32

SDL64_CFLAGS := -isystem .sdk/x86_64/include -I.sdk/x86_64/include/SDL3
SDL64_LIB := .sdk/x86_64/lib
SDL64_RUNTIME := .sdk/x86_64/lib
SYSROOT := .sdk/i686
GCC32LIB := $(shell dirname $$(gcc -m32 -print-file-name=libgcc.a))
CC32 := gcc -m32
CC64 := gcc

# Regenerate transformed game sources (script preserves mtimes when unchanged).
PREPARE_OUT := $(shell python3 tools/prepare_native_game.py >/dev/null 2>&1)
GAME_SRC := $(wildcard build/native/game/*/*.c)
GAME_OBJ_DIR := $(OBJ_DIR)/game
GAME_OBJ := $(patsubst build/native/game/%.c,$(GAME_OBJ_DIR)/%.o,$(GAME_SRC))

CORE_SRC := $(wildcard src/native/src/*.c)
CORE_OBJ_DIR := $(OBJ_DIR)/core
YMFM_OBJ_DIR := $(OBJ_DIR)/ymfm
YMFM_SRC := third_party/ymfm/ymfm_opn.cpp third_party/ymfm/ymfm_adpcm.cpp third_party/ymfm/ymfm_ssg.cpp
YMFM_OBJ := $(patsubst third_party/ymfm/%.cpp,$(YMFM_OBJ_DIR)/%.o,$(YMFM_SRC))
CORE_OBJ := $(patsubst src/native/src/%.c,$(CORE_OBJ_DIR)/%.o,$(CORE_SRC)) \
	$(CORE_OBJ_DIR)/tje_native_ymfm.o $(YMFM_OBJ)
META_OBJ := $(OBJ_DIR)/native_meta.o
NATIVE_SYMBOLS_OBJ := $(OBJ_DIR)/native_symbols.o
SERVICE_OBJ := $(OBJ_DIR)/service/tje_core_service.o

SRC := \
	src/main.c \
	src/assets.c \
	src/config.c \
	src/controls.c \
	src/input.c \
	src/launcher.c \
	src/netplay.c \
	src/overlay.c \
	src/render.c \
	src/rom.c \
	src/sha1.c \
	src/tje_core.c \
	src/ui.c

FRONT_OBJ_DIR := $(OBJ_DIR)/front
FRONT_OBJ := $(patsubst src/%.c,$(FRONT_OBJ_DIR)/%.o,$(SRC))
DEPS := $(FRONT_OBJ:.o=.d) $(SERVICE_OBJ:.o=.d) $(GAME_OBJ:.o=.d) $(CORE_OBJ:.o=.d)

FRONT_CFLAGS := -O2 -g -std=gnu11 -Wall -Wextra -Wno-unused-parameter \
	$(SDL64_CFLAGS) -Isrc -Ithird_party/font8x8
CORE_CFLAGS := -O2 -g -std=gnu99 -fpack-struct=2 -fsigned-char -fno-strict-aliasing -fno-pie -fno-pic \
	-isystem $(SYSROOT)/include -Isrc/native/game/include -Isrc/native/src -Isrc/native/generated
GAME_CFLAGS := -O2 -g -std=gnu89 -fpack-struct=2 -fsigned-char -fno-strict-aliasing -fno-pie -fno-pic \
	-isystem $(SYSROOT)/include -Isrc/native/game/include -include $(abspath src/native/src/tje_native_hw.h)
CXX := g++
CXX32FLAGS := -O2 -g -std=c++17 -fno-exceptions -fno-rtti -fno-strict-aliasing -fno-pie -fno-pic \
	-isystem $(SYSROOT)/include -Ithird_party/ymfm

LINK32_CORE := $(CC32) -no-pie -nostdlib \
	$(SERVICE_OBJ) $(GAME_OBJ) $(CORE_OBJ) $(META_OBJ) $(NATIVE_SYMBOLS_OBJ) \
	$(SYSROOT)/lib/crt1.o $(SYSROOT)/lib/crti.o $(GCC32LIB)/crtbegin.o \
	$(SYSROOT)/runtime/libstdc++.so.6 $(SYSROOT)/lib/libc.so.6 $(SYSROOT)/lib/libm.so.6 \
	$(SYSROOT)/lib/libc_nonshared.a $(GCC32LIB)/libgcc.a $(GCC32LIB)/libgcc_eh.a \
	$(SYSROOT)/lib/libgcc_s.so.1 $(GCC32LIB)/crtend.o $(SYSROOT)/lib/crtn.o \
	-Wl,--dynamic-linker=/lib/ld-linux.so.2 -Wl,--disable-new-dtags \
	-Wl,-rpath-link,$(SYSROOT)/runtime -Wl,-rpath,'$$ORIGIN'

.PHONY: all clean distclean run help gen-meta windows appimage flatpak packages FORCE

all: $(BIN)

help:
	@echo "Targets: all (default), clean, distclean, run, gen-meta, windows, appimage, flatpak, packages"

$(BIN): $(FRONT_OBJ) $(HELPER) $(LIB32_DIR)/.stamp $(LIB64_DIR)/.stamp
	$(CC64) $(FRONT_OBJ) -L$(SDL64_LIB) -lSDL3 -lm \
		-Wl,-rpath,'$$ORIGIN/lib64:$$ORIGIN/../lib/x86_64-linux-gnu' -o $@

$(HELPER): $(SERVICE_OBJ) $(GAME_OBJ) $(CORE_OBJ) $(META_OBJ) $(NATIVE_SYMBOLS_OBJ)
	@mkdir -p $(LIB32_DIR)
	$(LINK32_CORE) -o $@

$(LIB32_DIR)/.stamp: FORCE
	@mkdir -p $(LIB32_DIR)
	@cp -an $(SYSROOT)/runtime/. $(LIB32_DIR)/ 2>/dev/null || true
	@touch $@

$(LIB64_DIR)/.stamp: FORCE
	@mkdir -p $(LIB64_DIR)
	@cp -a $(SDL64_RUNTIME)/libSDL3.so* $(LIB64_DIR)/
	@touch $@

$(OBJ_DIR)/front/%.o: src/%.c | $(OBJ_DIR)
	@mkdir -p $(dir $@)
	$(CC64) $(FRONT_CFLAGS) -MMD -MP -c $< -o $@

$(SERVICE_OBJ): src/tje_core_service.c | $(OBJ_DIR)
	@mkdir -p $(dir $@)
	$(CC32) $(CORE_CFLAGS) -MMD -MP -c $< -o $@

$(GAME_OBJ_DIR)/%.o: build/native/game/%.c | $(OBJ_DIR)
	@mkdir -p $(dir $@)
	$(CC32) $(GAME_CFLAGS) -MMD -MP -c $< -o $@

$(CORE_OBJ_DIR)/%.o: src/native/src/%.c | $(OBJ_DIR)
	@mkdir -p $(dir $@)
	$(CC32) $(CORE_CFLAGS) -MMD -MP -c $< -o $@

$(YMFM_OBJ_DIR)/%.o: third_party/ymfm/%.cpp | $(OBJ_DIR)
	@mkdir -p $(dir $@)
	$(CXX) -m32 $(CXX32FLAGS) -MMD -MP -c $< -o $@

$(CORE_OBJ_DIR)/tje_native_ymfm.o: src/native/src/tje_native_ymfm.cpp | $(OBJ_DIR)
	@mkdir -p $(dir $@)
	$(CXX) -m32 $(CXX32FLAGS) -MMD -MP -c $< -o $@

$(META_OBJ): src/native/generated/native_meta.c src/native/generated/native_meta.h | $(OBJ_DIR)
	$(CC32) $(CORE_CFLAGS) -c $< -o $@

$(NATIVE_SYMBOLS_OBJ): src/native/generated/native_symbols.S | $(OBJ_DIR)
	$(CC32) -c $< -o $@

FORCE:

$(OBJ_DIR):
	mkdir -p $@

gen-meta:
	python3 tools/gen_native_meta.py --decomp "$(DECOMP_DIR)" --out src/native/generated

windows:
	tools/build_win32.sh

appimage: all
	tools/build_appimage.sh

flatpak: all
	tools/build_flatpak.sh

packages: appimage flatpak


run: all
	./$(BIN)

clean:
	rm -rf $(BUILD_DIR)

distclean: clean

-include $(DEPS)
