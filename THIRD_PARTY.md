# Third-party notes

No third-party source files are included. These projects were the reference:

- **Mesa** (RADV, radeonsi, ACO), MIT License: PM4 packet and register layouts for GFX8, the cache flush rules and the compute register layout described in `docs/RADV_COMPUTE_SGPRS.md`. `kernel/iq4xs_w8.bin` is this repo's own shader compiled by RADV's ACO compiler. https://gitlab.freedesktop.org/mesa/mesa
- **Linux kernel**, `amdgpu` driver (`gfx_v8_0.c`): packet sequence and register names. The programs use the kernel's public interface through its installed headers (`amdgpu_drm.h`). https://www.kernel.org
- **libdrm**, MIT License: linked at build time, not included. https://gitlab.freedesktop.org/mesa/drm
- **ggml / llama.cpp**, MIT License, Copyright (c) 2023-2026 The ggml authors: the IQ4_XS block format and its value table, used in `kernel/iq4xs_matvec.comp` and `kernel/iq4_raw.c`. https://github.com/ggml-org/llama.cpp
