OUT_DIR        ?= build
SH4DER_PVR_DIR ?= ../sh4der-pvr
SH4ZAM_DIR     ?= $(SH4DER_PVR_DIR)/third_party/sh4zam
KOSMATHS_DIR   ?= $(SH4DER_PVR_DIR)/third_party/kosmaths

CFLAGS  = -O2 -Wall -Wextra -Iinclude \
          -I$(SH4DER_PVR_DIR)/include \
          -I$(SH4ZAM_DIR)/include \
          -I$(KOSMATHS_DIR)/include

LIBS    = $(SH4DER_PVR_DIR)/build/libsh4der_core.a \
          $(SH4ZAM_DIR)/build/libsh4zam.a

DEMO_ELF    = $(OUT_DIR)/hacc_demo_60fps.elf
FIGHT_ELF   = $(OUT_DIR)/hacc_anime_fight_60fps.elf
PROBE01_ELF = $(OUT_DIR)/probe01_alu_proof.elf
PROBE02_ELF = $(OUT_DIR)/probe02_shader_doors.elf
PROBE03_ELF = $(OUT_DIR)/probe03_shader_vm.elf

.PHONY: all demo fight probes clean

all: demo fight probes

demo: $(DEMO_ELF)

fight: $(FIGHT_ELF)

probes: $(PROBE01_ELF) $(PROBE02_ELF) $(PROBE03_ELF)

$(OUT_DIR):
	mkdir -p $(OUT_DIR)

$(DEMO_ELF): examples/shader_demo_60fps/main.c include/hacc_vm.h | $(OUT_DIR)
	kos-cc $(CFLAGS) examples/shader_demo_60fps/main.c $(LIBS) -o $@

$(FIGHT_ELF): examples/anime_fight_60fps/main.c include/hacc_shaders.h | $(OUT_DIR)
	kos-cc $(CFLAGS) examples/anime_fight_60fps/main.c $(LIBS) -o $@

$(PROBE01_ELF): probes/01_alu_proof/main.c | $(OUT_DIR)
	kos-cc $(CFLAGS) probes/01_alu_proof/main.c $(LIBS) -o $@

$(PROBE02_ELF): probes/02_shader_doors/main.c | $(OUT_DIR)
	kos-cc $(CFLAGS) probes/02_shader_doors/main.c $(LIBS) -o $@

$(PROBE03_ELF): probes/03_shader_vm/main.c | $(OUT_DIR)
	kos-cc $(CFLAGS) probes/03_shader_vm/main.c $(LIBS) -o $@

clean:
	rm -rf $(OUT_DIR)
