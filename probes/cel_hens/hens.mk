# HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
# Run make cel-hens from a KallistiOS shell.
HENS_DIR := probes/cel_hens
HENS_OUT := $(OUT_DIR)/cel_hens
HENS_AO := $(SH4DER_PVR_DIR)/demo/psm/ao
HENS_ELF := $(HENS_OUT)/cel_hens.elf
HENS_SRC := $(HENS_DIR)/main.c
HENS_LIB := $(SH4DER_PVR_DIR)/src/sh4der_pvrx.c
HENS_ASSETS := $(HENS_OUT)/hero_hens.h $(HENS_OUT)/room_mesh.h
HENS_ASSETS += $(HENS_OUT)/room_boxes.h $(HENS_OUT)/hen_light.h

.PHONY: cel-hens
cel-hens: $(HENS_ELF)

$(HENS_ASSETS) &: $(HENS_DIR)/assets.py $(HENS_DIR)/room_data.py $(HENS_AO)/room_import.py \
                  $(wildcard $(HENS_AO)/room/export/*) $(HENS_AO)/../tools/bake_town.py \
                  $(HENS_AO)/../hero/tools/hero_hens.py
	$(PYTHON) $(HENS_DIR)/assets.py $(SH4DER_PVR_DIR) $(HENS_OUT)

$(HENS_ELF): $(HENS_SRC) $(HENS_ASSETS) $(wildcard $(HENS_DIR)/*.h) $(HACC_HDRS) \
             $(HENS_LIB) $(LIBS) $(wildcard $(HENS_AO)/*.h)
	kos-cc $(CFLAGS) -std=gnu11 -O2 -ffast-math -DKSMA_SQSEND_STAMP=1 \
		-DSH4DER_PVRX_HAVE_RTT -I$(HENS_OUT) -I$(HENS_AO) $(HENS_SRC) \
		$(HENS_LIB) $(LIBS) -o $@
