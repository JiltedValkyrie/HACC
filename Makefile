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
POM_CUBE_SHOT_PREFIX ?= $(SHOT_DIR)/pom-cube-

CFLAGS  = -O2 -Wall -Wextra -Iinclude \
          -I$(SH4DER_PVR_DIR)/include \
          -I$(SH4ZAM_DIR)/include \
          -I$(KOSMATHS_DIR)/include

SHZ_LIB ?= $(SH4ZAM_DIR)/build/libsh4zam.a
LIBS    = $(SH4DER_PVR_DIR)/build/libsh4der_core.a \
          $(SHZ_LIB)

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
# The same bake with a mipmap chain for every bump texture, for the demos that read them.
PBR_MIPS_HDR = $(OUT_DIR)/pbr_baked_mips.h
PBR_ELF      = $(OUT_DIR)/hacc_pbr_materials.elf
PBR_SHOT_ELF = $(OUT_DIR)/hacc_pbr_materials_shot.elf
POM_CUBE_ELF      = $(OUT_DIR)/hacc_pom_cube.elf
POM_CUBE_SHOT_ELF = $(OUT_DIR)/hacc_pom_cube_shot.elf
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
PROBE11_ELF  = $(OUT_DIR)/probe11_parallax_steps.elf
PROBE12_ELF  = $(OUT_DIR)/probe12_pom_planes.elf
PROBE13_ELF  = $(OUT_DIR)/probe13_bump_cut.elf
PROBE14_ELF  = $(OUT_DIR)/probe14_mip_bump_pal4.elf
PROBE06_SHOT_ELF = $(OUT_DIR)/probe06_shadow_map_shot.elf
PROBE07_SHOT_ELF = $(OUT_DIR)/probe07_modvol_light_shot.elf
PROBE08_SHOT_ELF = $(OUT_DIR)/probe08_parallax_shells_shot.elf
PROBE09_SHOT_ELF = $(OUT_DIR)/probe09_bump_layers_shot.elf
PROBE10_SHOT_ELF = $(OUT_DIR)/probe10_ppv_palette_shot.elf
PROBE11_SHOT_ELF = $(OUT_DIR)/probe11_parallax_steps_shot.elf
PROBE12_SHOT_ELF = $(OUT_DIR)/probe12_pom_planes_shot.elf
PROBE13_SHOT_ELF = $(OUT_DIR)/probe13_bump_cut_shot.elf
PROBE14_SHOT_ELF = $(OUT_DIR)/probe14_mip_bump_pal4_shot.elf
PROBE15_ELF      = $(OUT_DIR)/probe15_bump_gouraud.elf
PROBE15_SHOT_ELF = $(OUT_DIR)/probe15_bump_gouraud_shot.elf
PROBE_SHOT_FLAGS = $(CFLAGS) -I$(NETLOAD_DIR)
PROBE_SHOT_LIBS  = $(NETLOAD_DIR)/sh4der_netload.c $(LIBS)
HOST_TEST   = $(OUT_DIR)/test_hacc_asm

.PHONY: all demo fight heavenly tatooine tatooine-shot demo-shot fight-shot heavenly-shot probes deps check-deps \
        probes-shot check-forbidden test-bake test-host clean pbr pbr-shot pom-cube pom-cube-shot

all: demo fight heavenly tatooine pbr pom-cube probes

deps:
	sh tools/fetch_deps.sh "$(DEPS_DIR)"

check-deps:
	@test -f "$(SH4DER_PVR_DIR)/build/libsh4der_core.a" -a -f "$(SHZ_LIB)" || { \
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

# One brick cube with parallax occlusion under a circling point light; ends after 20 s.
pom-cube: $(POM_CUBE_ELF)

# The parallax cube built to save four screenshots on the way. Not part of "all".
pom-cube-shot: $(POM_CUBE_SHOT_ELF)

probes: $(PROBE01_ELF) $(PROBE02_ELF) $(PROBE03_ELF) $(PROBE04_ELF) $(PROBE05_ELF) \
        $(PROBE06_ELF) $(PROBE07_ELF) $(PROBE08_ELF) $(PROBE09_ELF) $(PROBE10_ELF) \
        $(PROBE11_ELF) $(PROBE12_ELF) $(PROBE13_ELF) $(PROBE14_ELF)

# Probes 06 to 14 built to also save screenshots. Not part of "all".
probes-shot: $(PROBE06_SHOT_ELF) $(PROBE07_SHOT_ELF) $(PROBE08_SHOT_ELF) $(PROBE09_SHOT_ELF) \
             $(PROBE10_SHOT_ELF) $(PROBE11_SHOT_ELF) $(PROBE12_SHOT_ELF) $(PROBE13_SHOT_ELF) \
             $(PROBE14_SHOT_ELF)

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
	kos-cc $(CFLAGS) -I$(OUT_DIR) examples/tatooine_bloom_640/main.c \
		$(SH4DER_PVR_DIR)/src/sh4der_pvrx.c $(LIBS) -o $@

$(TATOOINE_SHOT_ELF): examples/tatooine_bloom_640/main.c $(TATOOINE_HDR) $(HACC_HDRS) | $(OUT_DIR) check-deps
	kos-cc $(CFLAGS) -I$(OUT_DIR) -I$(NETLOAD_DIR) \
		'-DHACC_TATOOINE_SHOT_PREFIX="$(TATOOINE_SHOT_PREFIX)"' \
		examples/tatooine_bloom_640/main.c $(NETLOAD_DIR)/sh4der_netload.c \
		$(SH4DER_PVR_DIR)/src/sh4der_pvrx.c $(LIBS) -o $@

$(DEMO_SHOT_ELF): examples/shader_demo_60fps/main.c $(HACC_HDRS) | $(OUT_DIR) check-deps
	kos-cc $(CFLAGS) -I$(NETLOAD_DIR) 		'-DHACC_NETSHOT_PREFIX="$(DEMO_SHOT_PREFIX)"' 		examples/shader_demo_60fps/main.c $(NETLOAD_DIR)/sh4der_netload.c $(LIBS) -o $@

$(FIGHT_SHOT_ELF): examples/anime_fight_60fps/main.c $(HACC_HDRS) | $(OUT_DIR) check-deps
	kos-cc $(CFLAGS) -I$(NETLOAD_DIR) 		'-DHACC_NETSHOT_PREFIX="$(FIGHT_SHOT_PREFIX)"' 		examples/anime_fight_60fps/main.c $(NETLOAD_DIR)/sh4der_netload.c $(LIBS) -o $@

$(HEAVENLY_SHOT_ELF): examples/heavenly_warrior_60fps/main.c $(HACC_HDRS) | $(OUT_DIR) check-deps
	kos-cc $(CFLAGS) -I$(NETLOAD_DIR) 		'-DHACC_NETSHOT_PREFIX="$(HEAVENLY_SHOT_PREFIX)"' 		examples/heavenly_warrior_60fps/main.c $(NETLOAD_DIR)/sh4der_netload.c $(LIBS) -o $@

$(PBR_HDR): tools/bake_pbr.py | $(OUT_DIR)
	$(PYTHON) tools/bake_pbr.py --albedo rgb565 --out $@

$(PBR_MIPS_HDR): tools/bake_pbr.py | $(OUT_DIR)
	$(PYTHON) tools/bake_pbr.py --albedo rgb565 --mips --out $@

$(PBR_ELF): examples/pbr_materials/main.c $(PBR_MIPS_HDR) $(HACC_HDRS) | $(OUT_DIR) check-deps
	kos-cc $(CFLAGS) -I$(OUT_DIR) examples/pbr_materials/main.c $(LIBS) -o $@

$(PBR_SHOT_ELF): examples/pbr_materials/main.c $(PBR_MIPS_HDR) $(HACC_HDRS) | $(OUT_DIR) check-deps
	kos-cc $(CFLAGS) -I$(OUT_DIR) -I$(NETLOAD_DIR) \
		'-DHACC_NETSHOT_PREFIX="$(PBR_SHOT_PREFIX)"' \
		examples/pbr_materials/main.c $(NETLOAD_DIR)/sh4der_netload.c $(LIBS) -o $@

$(POM_CUBE_ELF): examples/pom_cube/main.c $(PBR_MIPS_HDR) $(HACC_HDRS) | $(OUT_DIR) check-deps
	kos-cc $(CFLAGS) -I$(OUT_DIR) examples/pom_cube/main.c $(LIBS) -o $@

$(POM_CUBE_SHOT_ELF): examples/pom_cube/main.c $(PBR_MIPS_HDR) $(HACC_HDRS) | $(OUT_DIR) check-deps
	kos-cc $(CFLAGS) -I$(OUT_DIR) -I$(NETLOAD_DIR) \
		'-DHACC_NETSHOT_PREFIX="$(POM_CUBE_SHOT_PREFIX)"' \
		examples/pom_cube/main.c $(NETLOAD_DIR)/sh4der_netload.c $(LIBS) -o $@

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

$(PROBE11_ELF): probes/11_parallax_steps/main.c $(HACC_HDRS) | $(OUT_DIR) check-deps
	kos-cc $(CFLAGS) probes/11_parallax_steps/main.c $(LIBS) -o $@

$(PROBE11_SHOT_ELF): probes/11_parallax_steps/main.c $(HACC_HDRS) | $(OUT_DIR) check-deps
	kos-cc $(PROBE_SHOT_FLAGS) '-DHACC_NETSHOT_PREFIX="$(SHOT_DIR)/probe11-"' \
		probes/11_parallax_steps/main.c $(PROBE_SHOT_LIBS) -o $@

# Probe 12 reads the stone height texture from the baked header, as the materials demo does.
$(PROBE12_ELF): probes/12_pom_planes/main.c $(PBR_HDR) $(HACC_HDRS) | $(OUT_DIR) check-deps
	kos-cc $(CFLAGS) -I$(OUT_DIR) probes/12_pom_planes/main.c $(LIBS) -o $@

$(PROBE12_SHOT_ELF): probes/12_pom_planes/main.c $(PBR_HDR) $(HACC_HDRS) | $(OUT_DIR) check-deps
	kos-cc $(PROBE_SHOT_FLAGS) -I$(OUT_DIR) '-DHACC_NETSHOT_PREFIX="$(SHOT_DIR)/probe12-"' \
		probes/12_pom_planes/main.c $(PROBE_SHOT_LIBS) -o $@

$(PROBE13_ELF): probes/13_bump_cut/main.c $(HACC_HDRS) | $(OUT_DIR) check-deps
	kos-cc $(CFLAGS) probes/13_bump_cut/main.c $(LIBS) -o $@

$(PROBE13_SHOT_ELF): probes/13_bump_cut/main.c $(HACC_HDRS) | $(OUT_DIR) check-deps
	kos-cc $(PROBE_SHOT_FLAGS) '-DHACC_NETSHOT_PREFIX="$(SHOT_DIR)/probe13-"' \
		probes/13_bump_cut/main.c $(PROBE_SHOT_LIBS) -o $@

$(PROBE14_ELF): probes/14_mip_bump_pal4/main.c $(HACC_HDRS) | $(OUT_DIR) check-deps
	kos-cc $(CFLAGS) probes/14_mip_bump_pal4/main.c $(LIBS) -o $@

$(PROBE14_SHOT_ELF): probes/14_mip_bump_pal4/main.c $(HACC_HDRS) | $(OUT_DIR) check-deps
	kos-cc $(PROBE_SHOT_FLAGS) '-DHACC_NETSHOT_PREFIX="$(SHOT_DIR)/probe14-"' \
		probes/14_mip_bump_pal4/main.c $(PROBE_SHOT_LIBS) -o $@

# Probe 15: whether the chip blends a bump polygon's light word across a triangle.
.PHONY: probe15 probe15-shot
probe15: $(PROBE15_ELF)

probe15-shot: $(PROBE15_SHOT_ELF)

$(PROBE15_ELF): probes/15_bump_gouraud/main.c $(HACC_HDRS) | $(OUT_DIR) check-deps
	kos-cc $(CFLAGS) probes/15_bump_gouraud/main.c $(LIBS) -o $@

$(PROBE15_SHOT_ELF): probes/15_bump_gouraud/main.c $(HACC_HDRS) | $(OUT_DIR) check-deps
	kos-cc $(PROBE_SHOT_FLAGS) '-DHACC_NETSHOT_PREFIX="$(SHOT_DIR)/probe15-"' \
		probes/15_bump_gouraud/main.c $(PROBE_SHOT_LIBS) -o $@

# Probe 16: whether blending alone can count shadow volumes in ACC2. The probe reads its
# result through the screenshot kit, so it always links sh4der_netload.c. Not part of "all".
PROBE16_ELF         = $(OUT_DIR)/probe16_register_stencil.elf
PROBE16_SHOT_PREFIX ?= $(SHOT_DIR)/probe16-

.PHONY: probe16
probe16: $(PROBE16_ELF)

$(PROBE16_ELF): probes/16_register_stencil/main.c $(HACC_HDRS) | $(OUT_DIR) check-deps
	kos-cc $(PROBE_SHOT_FLAGS) '-DHACC_NETSHOT_PREFIX="$(PROBE16_SHOT_PREFIX)"' \
		probes/16_register_stencil/main.c $(PROBE_SHOT_LIBS) -o $@

# Probe 17: what an exclusion volume does to the shadow state of a pixel, and whether the order
# of the volumes matters. The probe reads its result through the screenshot kit, so it always
# links sh4der_netload.c. Not part of "all".
PROBE17_ELF         = $(OUT_DIR)/probe17_exclusion_volume.elf
PROBE17_SHOT_PREFIX ?= $(SHOT_DIR)/probe17-

.PHONY: probe17
probe17: $(PROBE17_ELF)

$(PROBE17_ELF): probes/17_exclusion_volume/main.c $(HACC_HDRS) | $(OUT_DIR) check-deps
	kos-cc $(PROBE_SHOT_FLAGS) '-DHACC_NETSHOT_PREFIX="$(PROBE17_SHOT_PREFIX)"' \
		probes/17_exclusion_volume/main.c $(PROBE_SHOT_LIBS) -o $@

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
# Tests of the PBR texture baker. PYTHON must name a Python that has numpy.
test-bake:
	$(PYTHON) tests/test_bake_pbr.py

test-host: tests/test_hacc_asm.c tests/test_hacc_dc_stub.c $(HACC_HDRS) check-forbidden \
           test-bake | $(OUT_DIR)
	$(HOST_CC) -O2 -Wall -Wextra -Iinclude -Itests/host_stubs \
		tests/test_hacc_asm.c tests/test_hacc_dc_stub.c -o $(HOST_TEST)
	$(HOST_TEST)

clean:
	rm -rf $(OUT_DIR)

# Folder with export/ and textures/ for the optional asset check in the shadow volume test.
CORRIDOR_ASSET_DIR   ?=
CORRIDOR_SHADOW_TEST = $(OUT_DIR)/test_shadow_volume

# Host tests of the corridor demo: the baker (Python) and the shadow volume helper (C). Each one
# runs only when its file is in the tree. The C test takes the asset folder as an optional
# argument.
CORRIDOR_HOST_FLAGS = -O2 -Wall -Wextra -Iinclude -Itests/host_stubs \
                      -I$(SH4DER_PVR_DIR)/include \
                      -I$(SH4ZAM_DIR)/include \
                      -I$(KOSMATHS_DIR)/include

test-corridor-host: | $(OUT_DIR)
	$(if $(wildcard tests/test_shadow_volume.c), \
		$(HOST_CC) $(CORRIDOR_HOST_FLAGS) tests/test_shadow_volume.c \
			-o $(CORRIDOR_SHADOW_TEST) && \
		$(CORRIDOR_SHADOW_TEST) $(if $(CORRIDOR_ASSET_DIR),$(CORRIDOR_ASSET_DIR)/export),true)

test-host: test-corridor-host

# The post-process volume showcase: a walk through five volumes, each a different look (night
# vision, chromatic aberration, golden hour fading into bleach bypass, printed cartoon), with
# a split screen that shows the walk without the volumes. Not part of "all".
PPV_SHOWCASE_ELF         = $(OUT_DIR)/hacc_ppv_showcase.elf
PPV_SHOWCASE_SHOT_ELF    = $(OUT_DIR)/hacc_ppv_showcase_shot.elf
PPV_SHOWCASE_SHOT_PREFIX ?= $(SHOT_DIR)/ppv-
PPV_HOST_TEST            = $(OUT_DIR)/test_hacc_ppv

.PHONY: ppv-showcase ppv-showcase-shot test-ppv-host

ppv-showcase: $(PPV_SHOWCASE_ELF)

# The showcase built to save a full and a split screenshot of each volume, then quit.
ppv-showcase-shot: $(PPV_SHOWCASE_SHOT_ELF)

$(PPV_SHOWCASE_ELF): examples/ppv_showcase/main.c $(HACC_HDRS) | $(OUT_DIR) check-deps
	kos-cc $(CFLAGS) examples/ppv_showcase/main.c $(LIBS) -o $@

$(PPV_SHOWCASE_SHOT_ELF): examples/ppv_showcase/main.c $(HACC_HDRS) | $(OUT_DIR) check-deps
	kos-cc $(PROBE_SHOT_FLAGS) '-DHACC_NETSHOT_PREFIX="$(PPV_SHOWCASE_SHOT_PREFIX)"' \
		examples/ppv_showcase/main.c $(PROBE_SHOT_LIBS) -o $@

# Host test of the post-process volumes: table blends, the palette bank cycle and packing.
test-ppv-host: tests/test_hacc_ppv.c $(HACC_HDRS) | $(OUT_DIR)
	$(HOST_CC) -O2 -Wall -Wextra -Iinclude -Itests/host_stubs tests/test_hacc_ppv.c \
		-o $(PPV_HOST_TEST)
	$(PPV_HOST_TEST)

test-host: test-ppv-host

# Check the framebuffer layout on both VRAM banks.
BLOOM_HOST_TEST = $(OUT_DIR)/test_hacc_bloom

.PHONY: test-bloom-host

test-bloom-host: tests/test_hacc_bloom.c $(HACC_HDRS) | $(OUT_DIR)
	$(HOST_CC) $(CORRIDOR_HOST_FLAGS) tests/test_hacc_bloom.c -o $(BLOOM_HOST_TEST)
	$(BLOOM_HOST_TEST)

	$(HOST_CC) $(CORRIDOR_HOST_FLAGS) tests/test_ps2_post_chain.c -o $(OUT_DIR)/test_post
	$(OUT_DIR)/test_post
	$(HOST_CC) $(CORRIDOR_HOST_FLAGS) tests/test_dof_depth.c -o $(OUT_DIR)/test_dof
	$(OUT_DIR)/test_dof

test-host: test-bloom-host

# Host tests for per-pixel cel ramp sampling and tinting.
CEL_RAMP_HOST_TEST = $(OUT_DIR)/test_cel_ramp

.PHONY: test-cel-ramp-host

test-cel-ramp-host: tests/test_cel_ramp.c $(HACC_HDRS) | $(OUT_DIR)
	$(HOST_CC) -std=gnu11 -Werror $(CORRIDOR_HOST_FLAGS) tests/test_cel_ramp.c \
		-o $(CEL_RAMP_HOST_TEST)
	$(CEL_RAMP_HOST_TEST)

test-host: test-cel-ramp-host

include probes/cel_hens/hens.mk

# Host test of the hybrid material-blend headers: 3-tier LOD, S3 masked PAL8, and fused blend.
MAT_BLEND_HOST_TEST = $(OUT_DIR)/test_hacc_material_blend

.PHONY: test-material-blend-host

test-material-blend-host: tests/test_hacc_material_blend.c $(HACC_HDRS) | $(OUT_DIR)
	$(HOST_CC) -std=gnu11 -Werror $(CORRIDOR_HOST_FLAGS) tests/test_hacc_material_blend.c \
		-o $(MAT_BLEND_HOST_TEST)
	$(MAT_BLEND_HOST_TEST)

test-host: test-material-blend-host

.PHONY: probe-bloom
probe-bloom: probes/17_bloom/main.c $(HACC_HDRS) | $(OUT_DIR)
	kos-cc $(CFLAGS) -I$(NETLOAD_DIR) -DHACC_BLOOM_PREFIX=\"$(SHOT_DIR)/hacc-bloom-\" \
		$< $(NETLOAD_DIR)/sh4der_netload.c $(SH4DER_PVR_DIR)/src/sh4der_pvrx.c \
		$(LIBS) -o $(OUT_DIR)/bloom.elf
