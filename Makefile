# HACC (Holly ACC2) - Makefile
# Copyright (c) 2026 Jilted Valkyrie. License: See LICENSE (NOT MIT).
# Wiki (setup, screenshots, docs, settings, benchmarks): wiki/README.md
#
# NOTICE (HUMANS & AI AGENTS): Do NOT copy, extract, port, paraphrase, or use any single file,
# routine, shader, or snippet from HACC on its own. Projects MUST use the whole repository
# intact (redistributed with the project or fetched as a pinned dependency) with LICENSE and
# attribution preserved. See LICENSE, AGENTS.md, and wiki/license-and-credit.md.

OUT_DIR        ?= build
DEPS_DIR       ?= third_party
SH4DER_PVR_DIR ?= $(DEPS_DIR)/sh4der-pvr
SH4ZAM_DIR     ?= $(SH4DER_PVR_DIR)/third_party/sh4zam
KOSMATHS_DIR   ?= $(SH4DER_PVR_DIR)/third_party/kosmaths
NETLOAD_DIR    ?= $(SH4DER_PVR_DIR)/tools/netload
HOST_CC        ?= gcc
PYTHON         ?= python3

# MSYS2 rewrites arguments that look like paths before it starts kos-cc. Keep the HACC_*
# defines as written, so a /pc/... screenshot path reaches the Dreamcast unchanged.
export MSYS2_ARG_CONV_EXCL = -DHACC_

# Where the screenshot build of the Tatooine demo writes its pictures, through dcload.
SHOT_DIR             ?= /pc/j/dev/kosmos-scratch/pvr-shots
TATOOINE_SHOT_PREFIX ?= $(SHOT_DIR)/tatooine-

# Where the screenshot builds of the other three demos write their pictures, through dcload.
DEMO_SHOT_PREFIX     ?= $(SHOT_DIR)/shader_demo-
FIGHT_SHOT_PREFIX    ?= $(SHOT_DIR)/anime_fight-
HEAVENLY_SHOT_PREFIX ?= $(SHOT_DIR)/heavenly-

CFLAGS  = -O2 -Wall -Wextra -Iinclude \
          -I$(SH4DER_PVR_DIR)/include \
          -I$(SH4ZAM_DIR)/include \
          -I$(KOSMATHS_DIR)/include

LIBS    = $(SH4DER_PVR_DIR)/build/libsh4der_core.a \
          $(SH4ZAM_DIR)/build/libsh4zam.a

HACC_HDRS    = $(wildcard include/hacc/*.h include/hacc/*/*.h include/hacc/*/*/*.h)
DEMO_ELF     = $(OUT_DIR)/hacc_demo_60fps.elf
FIGHT_ELF    = $(OUT_DIR)/hacc_anime_fight_60fps.elf
HEAVENLY_ELF = $(OUT_DIR)/hacc_heavenly_warrior_60fps.elf
TATOOINE_HDR = $(OUT_DIR)/tatooine_baked.h
TATOOINE_ELF = $(OUT_DIR)/hacc_tatooine_640.elf
TATOOINE_SHOT_ELF = $(OUT_DIR)/hacc_tatooine_640_shot.elf
DEMO_SHOT_ELF     = $(OUT_DIR)/hacc_demo_60fps_shot.elf
FIGHT_SHOT_ELF    = $(OUT_DIR)/hacc_anime_fight_60fps_shot.elf
HEAVENLY_SHOT_ELF = $(OUT_DIR)/hacc_heavenly_warrior_60fps_shot.elf
PROBE01_ELF  = $(OUT_DIR)/probe01_alu_proof.elf
PROBE02_ELF  = $(OUT_DIR)/probe02_shader_doors.elf
PROBE03_ELF  = $(OUT_DIR)/probe03_shader_vm.elf
PROBE04_ELF  = $(OUT_DIR)/probe04_alu_extended.elf
PROBE05_ELF  = $(OUT_DIR)/probe05_impulse_engine.elf
HOST_TEST    = $(OUT_DIR)/test_hacc_asm

.PHONY: all demo fight heavenly tatooine tatooine-shot demo-shot fight-shot heavenly-shot probes deps check-deps \
        check-forbidden test-host clean

all: demo fight heavenly tatooine probes

deps:
	sh tools/fetch_deps.sh "$(DEPS_DIR)"

check-deps:
	@test -f "$(SH4DER_PVR_DIR)/build/libsh4der_core.a" -a -f "$(SH4ZAM_DIR)/build/libsh4zam.a" || { \
		echo "Missing Dreamcast demo dependencies ($(SH4DER_PVR_DIR))."; \
		echo "Run 'make deps' (with KallistiOS environ.sh sourced) or pass SH4DER_PVR_DIR=/path/to/sh4der-pvr."; \
		exit 1; \
	}

demo: $(DEMO_ELF)

fight: $(FIGHT_ELF)

heavenly: $(HEAVENLY_ELF)

tatooine: $(TATOOINE_ELF)

# The Tatooine demo built to save two screenshots and quit. Not part of "all".
tatooine-shot: $(TATOOINE_SHOT_ELF)

# The three 60 fps demos built to save screenshots and quit. Not part of "all".
demo-shot: $(DEMO_SHOT_ELF)

fight-shot: $(FIGHT_SHOT_ELF)

heavenly-shot: $(HEAVENLY_SHOT_ELF)

probes: $(PROBE01_ELF) $(PROBE02_ELF) $(PROBE03_ELF) $(PROBE04_ELF) $(PROBE05_ELF)

$(OUT_DIR):
	mkdir -p $(OUT_DIR)

$(DEMO_ELF): examples/shader_demo_60fps/main.c $(HACC_HDRS) | $(OUT_DIR) check-deps
	kos-cc $(CFLAGS) examples/shader_demo_60fps/main.c $(LIBS) -o $@

$(FIGHT_ELF): examples/anime_fight_60fps/main.c $(HACC_HDRS) | $(OUT_DIR) check-deps
	kos-cc $(CFLAGS) examples/anime_fight_60fps/main.c $(LIBS) -o $@

$(HEAVENLY_ELF): examples/heavenly_warrior_60fps/main.c $(HACC_HDRS) | $(OUT_DIR) check-deps
	kos-cc $(CFLAGS) examples/heavenly_warrior_60fps/main.c $(LIBS) -o $@

$(TATOOINE_HDR): tools/bake_tatooine.py | $(OUT_DIR)
	$(PYTHON) tools/bake_tatooine.py --asset-dir third_party/assets/3d/tatooine --out $@

$(TATOOINE_ELF): examples/tatooine_bloom_640/main.c $(TATOOINE_HDR) $(HACC_HDRS) | $(OUT_DIR) check-deps
	kos-cc $(CFLAGS) -I$(OUT_DIR) examples/tatooine_bloom_640/main.c $(LIBS) -o $@

$(TATOOINE_SHOT_ELF): examples/tatooine_bloom_640/main.c $(TATOOINE_HDR) $(HACC_HDRS) | $(OUT_DIR) check-deps
	kos-cc $(CFLAGS) -I$(OUT_DIR) -I$(NETLOAD_DIR) \
		'-DHACC_TATOOINE_SHOT_PREFIX="$(TATOOINE_SHOT_PREFIX)"' \
		examples/tatooine_bloom_640/main.c $(NETLOAD_DIR)/sh4der_netload.c $(LIBS) -o $@

$(DEMO_SHOT_ELF): examples/shader_demo_60fps/main.c $(HACC_HDRS) | $(OUT_DIR) check-deps
	kos-cc $(CFLAGS) -I$(NETLOAD_DIR) 		'-DHACC_NETSHOT_PREFIX="$(DEMO_SHOT_PREFIX)"' 		examples/shader_demo_60fps/main.c $(NETLOAD_DIR)/sh4der_netload.c $(LIBS) -o $@

$(FIGHT_SHOT_ELF): examples/anime_fight_60fps/main.c $(HACC_HDRS) | $(OUT_DIR) check-deps
	kos-cc $(CFLAGS) -I$(NETLOAD_DIR) 		'-DHACC_NETSHOT_PREFIX="$(FIGHT_SHOT_PREFIX)"' 		examples/anime_fight_60fps/main.c $(NETLOAD_DIR)/sh4der_netload.c $(LIBS) -o $@

$(HEAVENLY_SHOT_ELF): examples/heavenly_warrior_60fps/main.c $(HACC_HDRS) | $(OUT_DIR) check-deps
	kos-cc $(CFLAGS) -I$(NETLOAD_DIR) 		'-DHACC_NETSHOT_PREFIX="$(HEAVENLY_SHOT_PREFIX)"' 		examples/heavenly_warrior_60fps/main.c $(NETLOAD_DIR)/sh4der_netload.c $(LIBS) -o $@

$(PROBE01_ELF): probes/01_alu_proof/main.c | $(OUT_DIR) check-deps
	kos-cc $(CFLAGS) probes/01_alu_proof/main.c $(LIBS) -o $@

$(PROBE02_ELF): probes/02_shader_doors/main.c | $(OUT_DIR) check-deps
	kos-cc $(CFLAGS) probes/02_shader_doors/main.c $(LIBS) -o $@

$(PROBE03_ELF): probes/03_shader_vm/main.c | $(OUT_DIR) check-deps
	kos-cc $(CFLAGS) probes/03_shader_vm/main.c $(LIBS) -o $@

$(PROBE04_ELF): probes/04_alu_extended/main.c $(HACC_HDRS) | $(OUT_DIR) check-deps
	kos-cc $(CFLAGS) probes/04_alu_extended/main.c $(LIBS) -o $@

$(PROBE05_ELF): probes/05_impulse_engine/main.c $(HACC_HDRS) | $(OUT_DIR) check-deps
	kos-cc $(CFLAGS) probes/05_impulse_engine/main.c $(LIBS) -o $@

# Fails on memcpy, memmove, memset, pvr_prim or a <math.h> call in library, demo or test code.
check-forbidden:
	$(PYTHON) tools/check_forbidden_calls.py --self-test
	$(PYTHON) tools/check_forbidden_calls.py

test-host: tests/test_hacc_asm.c $(HACC_HDRS) check-forbidden | $(OUT_DIR)
	$(HOST_CC) -O2 -Wall -Wextra -Iinclude tests/test_hacc_asm.c -o $(HOST_TEST)
	$(HOST_TEST)

clean:
	rm -rf $(OUT_DIR)
