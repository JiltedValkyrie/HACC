# HACC Shader Language by Jilted Valkyrie, 2027. MIT License.
# Run from the HACC root with KallistiOS environ.sh sourced.
include Makefile

BLEND_DIR = probes/material_blend
BLEND_HDR = $(OUT_DIR)/blend_baked.h
BLEND_ELF = $(OUT_DIR)/hacc_material_blend.elf

.PHONY: material-blend
material-blend: $(BLEND_ELF)

$(BLEND_HDR): $(BLEND_DIR)/bake.py tools/bake_pbr.py | $(OUT_DIR)
	$(PYTHON) $< --out $@

$(BLEND_ELF): $(BLEND_DIR)/main.c $(wildcard $(BLEND_DIR)/*.h) $(BLEND_HDR) $(HACC_HDRS) \
              $(BLEND_DIR)/blend.mk | $(OUT_DIR) check-deps
	kos-cc $(CFLAGS) -Werror -std=gnu11 -I$(OUT_DIR) $< $(LIBS) -o $@
