# HACC (Holly ACC2) - Makefile
# HACC Shader Language by Jilted Valkyrie, 2027. MIT License.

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
PBR_SHOT_PREFIX      ?= $(SHOT_DIR)/pbr-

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
PBR_HDR      = $(OUT_DIR)/pbr_baked.h
PBR_ELF      = $(OUT_DIR)/hacc_pbr_materials.elf
PBR_SHOT_ELF = $(OUT_DIR)/hacc_pbr_materials_shot.elf
PROBE01_ELF = $(OUT_DIR)/probe01_alu_proof.elf
PROBE02_ELF  = $(OUT_DIR)/probe02_shader_doors.elf
PROBE03_ELF  = $(OUT_DIR)/probe03_shader_vm.elf
PROBE04_ELF  = $(OUT_DIR)/probe04_alu_extended.elf
PROBE05_ELF  = $(OUT_DIR)/probe05_impulse_engine.elf
PROBE06_ELF  = $(OUT_DIR)/probe06_shadow_map.elf
PROBE07_ELF  = $(OUT_DIR)/probe07_modvol_light.elf
PROBE08_ELF  = $(OUT_DIR)/probe08_parallax_shells.elf
PROBE09_ELF  = $(OUT_DIR)/probe09_bump_layers.elf
PROBE10_ELF  = $(OUT_DIR)/probe10_ppv_palette.elf
PROBE06_SHOT_ELF = $(OUT_DIR)/probe06_shadow_map_shot.elf
PROBE07_SHOT_ELF = $(OUT_DIR)/probe07_modvol_light_shot.elf
PROBE08_SHOT_ELF = $(OUT_DIR)/probe08_parallax_shells_shot.elf
PROBE09_SHOT_ELF = $(OUT_DIR)/probe09_bump_layers_shot.elf
PROBE10_SHOT_ELF = $(OUT_DIR)/probe10_ppv_palette_shot.elf
PROBE_SHOT_FLAGS = $(CFLAGS) -I$(NETLOAD_DIR)
PROBE_SHOT_LIBS  = $(NETLOAD_DIR)/sh4der_netload.c $(LIBS)
HOST_TEST   = $(OUT_DIR)/test_hacc_asm

.PHONY: all demo fight heavenly tatooine tatooine-shot demo-shot fight-shot heavenly-shot probes deps check-deps \
        probes-shot check-forbidden test-host clean pbr pbr-shot

all: demo fight heavenly tatooine pbr probes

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

# The materials demo: brick, dry stone, ground, wood and paint on three turning objects.
pbr: $(PBR_ELF)

# The materials demo built to save one screenshot of each material set and quit. Not part of "all".
pbr-shot: $(PBR_SHOT_ELF)

probes: $(PROBE01_ELF) $(PROBE02_ELF) $(PROBE03_ELF) $(PROBE04_ELF) $(PROBE05_ELF) \
        $(PROBE06_ELF) $(PROBE07_ELF) $(PROBE08_ELF) $(PROBE09_ELF) $(PROBE10_ELF)

# Probes 06 to 10 built to also save screenshots. Not part of "all".
probes-shot: $(PROBE06_SHOT_ELF) $(PROBE07_SHOT_ELF) $(PROBE08_SHOT_ELF) $(PROBE09_SHOT_ELF) \
             $(PROBE10_SHOT_ELF)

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

$(PBR_HDR): tools/bake_pbr.py | $(OUT_DIR)
	$(PYTHON) tools/bake_pbr.py --albedo rgb565 --out $@

$(PBR_ELF): examples/pbr_materials/main.c $(PBR_HDR) $(HACC_HDRS) | $(OUT_DIR) check-deps
	kos-cc $(CFLAGS) -I$(OUT_DIR) examples/pbr_materials/main.c $(LIBS) -o $@

$(PBR_SHOT_ELF): examples/pbr_materials/main.c $(PBR_HDR) $(HACC_HDRS) | $(OUT_DIR) check-deps
	kos-cc $(CFLAGS) -I$(OUT_DIR) -I$(NETLOAD_DIR) \
		'-DHACC_NETSHOT_PREFIX="$(PBR_SHOT_PREFIX)"' \
		examples/pbr_materials/main.c $(NETLOAD_DIR)/sh4der_netload.c $(LIBS) -o $@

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

$(PROBE06_ELF): probes/06_shadow_map/main.c $(HACC_HDRS) | $(OUT_DIR) check-deps
	kos-cc $(CFLAGS) probes/06_shadow_map/main.c $(LIBS) -o $@

$(PROBE07_ELF): probes/07_modvol_light/main.c $(HACC_HDRS) | $(OUT_DIR) check-deps
	kos-cc $(CFLAGS) probes/07_modvol_light/main.c $(LIBS) -o $@

$(PROBE08_ELF): probes/08_parallax_shells/main.c $(HACC_HDRS) | $(OUT_DIR) check-deps
	kos-cc $(CFLAGS) probes/08_parallax_shells/main.c $(LIBS) -o $@

$(PROBE09_ELF): probes/09_bump_layers/main.c $(HACC_HDRS) | $(OUT_DIR) check-deps
	kos-cc $(CFLAGS) probes/09_bump_layers/main.c $(LIBS) -o $@

$(PROBE09_SHOT_ELF): probes/09_bump_layers/main.c $(HACC_HDRS) | $(OUT_DIR) check-deps
	kos-cc $(PROBE_SHOT_FLAGS) '-DHACC_NETSHOT_PREFIX="$(SHOT_DIR)/probe09-"' \
		probes/09_bump_layers/main.c $(PROBE_SHOT_LIBS) -o $@

$(PROBE10_ELF): probes/10_ppv_palette/main.c $(HACC_HDRS) | $(OUT_DIR) check-deps
	kos-cc $(CFLAGS) probes/10_ppv_palette/main.c $(LIBS) -o $@

$(PROBE10_SHOT_ELF): probes/10_ppv_palette/main.c $(HACC_HDRS) | $(OUT_DIR) check-deps
	kos-cc $(PROBE_SHOT_FLAGS) '-DHACC_NETSHOT_PREFIX="$(SHOT_DIR)/probe10-"' \
		probes/10_ppv_palette/main.c $(PROBE_SHOT_LIBS) -o $@

$(PROBE06_SHOT_ELF): probes/06_shadow_map/main.c $(HACC_HDRS) | $(OUT_DIR) check-deps
	kos-cc $(PROBE_SHOT_FLAGS) '-DHACC_NETSHOT_PREFIX="$(SHOT_DIR)/probe06-"' \
		probes/06_shadow_map/main.c $(PROBE_SHOT_LIBS) -o $@

$(PROBE07_SHOT_ELF): probes/07_modvol_light/main.c $(HACC_HDRS) | $(OUT_DIR) check-deps
	kos-cc $(PROBE_SHOT_FLAGS) '-DHACC_NETSHOT_PREFIX="$(SHOT_DIR)/probe07-"' \
		probes/07_modvol_light/main.c $(PROBE_SHOT_LIBS) -o $@

$(PROBE08_SHOT_ELF): probes/08_parallax_shells/main.c $(HACC_HDRS) | $(OUT_DIR) check-deps
	kos-cc $(PROBE_SHOT_FLAGS) '-DHACC_NETSHOT_PREFIX="$(SHOT_DIR)/probe08-"' \
		probes/08_parallax_shells/main.c $(PROBE_SHOT_LIBS) -o $@

# Fails on memcpy, memmove, memset, pvr_prim or a <math.h> call in library, demo or test code.
check-forbidden:
	$(PYTHON) tools/check_forbidden_calls.py --self-test
	$(PYTHON) tools/check_forbidden_calls.py

# The second test file is built as if for the Dreamcast against the stand-in KallistiOS header.
test-host: tests/test_hacc_asm.c tests/test_hacc_dc_stub.c $(HACC_HDRS) check-forbidden | $(OUT_DIR)
	$(HOST_CC) -O2 -Wall -Wextra -Iinclude -Itests/host_stubs \
		tests/test_hacc_asm.c tests/test_hacc_dc_stub.c -o $(HOST_TEST)
	$(HOST_TEST)

clean:
	rm -rf $(OUT_DIR)

# Host test of the wide bloom: no pass samples past the picture in its texture, and the
# edge feather's grid and colour mix.
BLOOM_HOST_TEST = $(OUT_DIR)/test_hacc_bloom_wide

.PHONY: test-bloom-host

test-bloom-host: tests/test_hacc_bloom_wide.c $(HACC_HDRS) | $(OUT_DIR)
	$(HOST_CC) -O2 -Wall -Wextra -Iinclude -Itests/host_stubs \
		-I$(SH4DER_PVR_DIR)/include -I$(SH4ZAM_DIR)/include -I$(KOSMATHS_DIR)/include \
		tests/test_hacc_bloom_wide.c -o $(BLOOM_HOST_TEST)
	$(BLOOM_HOST_TEST)

test-host: test-bloom-host
