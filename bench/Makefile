# Neolite benches. Needs: libdrm-dev, libvulkan-dev, clang (+ llvm for disasm).
CC      ?= cc
CLANG   ?= clang
OBJDUMP ?= llvm-objdump
CFLAGS  ?= -O2 -g -Wall -Wextra -std=gnu11
DRM_CFLAGS := $(shell pkg-config --cflags libdrm_amdgpu libdrm 2>/dev/null || echo -I/usr/include/libdrm)
DRM_LIBS   := $(shell pkg-config --libs libdrm_amdgpu libdrm 2>/dev/null || echo -ldrm_amdgpu -ldrm)
GLSLC      := $(shell command -v glslc 2>/dev/null)

all: vk_bench raw_bench shader.o coh_vk coh_raw coh_shader.o $(if $(GLSLC),bump.spv coh.spv)

vk_bench: vk_bench.c common.h bump_spv.h
	$(CC) $(CFLAGS) -o $@ vk_bench.c -lvulkan -lm

raw_bench: raw_bench.c common.h
	$(CC) $(CFLAGS) $(DRM_CFLAGS) -o $@ raw_bench.c $(DRM_LIBS) -lm

shader.o: shader.s
	$(CLANG) --target=amdgcn-amd-amdhsa -mcpu=gfx803 -x assembler -c $< -o $@

# coherence test (multi-CU producer/consumer)
coh_vk: coh_vk.c coh_common.h coh_spv.h
	$(CC) $(CFLAGS) -o $@ coh_vk.c -lvulkan -lm

coh_raw: coh_raw.c coh_common.h
	$(CC) $(CFLAGS) $(DRM_CFLAGS) -o $@ coh_raw.c $(DRM_LIBS) -lm

coh_shader.o: coh_shader.s
	$(CLANG) --target=amdgcn-amd-amdhsa -mcpu=gfx803 -x assembler -c $< -o $@

coh.spv: coh.comp
	$(GLSLC) --target-env=vulkan1.0 -O $< -o $@

# optional: only built when glslc exists; vk_bench then prefers it over the embedded SPIR-V
bump.spv: bump.comp
	$(GLSLC) --target-env=vulkan1.0 -O $< -o $@

disasm: shader.o coh_shader.o
	$(OBJDUMP) -d --mcpu=gfx803 shader.o coh_shader.o

clean:
	rm -f vk_bench raw_bench shader.o bump.spv coh_vk coh_raw coh_shader.o coh.spv

.PHONY: all disasm clean
