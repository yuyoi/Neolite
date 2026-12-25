# RADV compute shader inputs on GFX8 (Mesa 25.0.7): notes for the replay

Written for a recorder that replays RADV's work. Read from the Mesa 25.0.7 source (tag `mesa-25.0.7`, `src/amd/vulkan/` unless noted). Line numbers are from that tag. Nothing here was run. Items marked **(unverified)** I did not read in source.

Your IQ4 finding (s0-1 ring offsets, s2 set pointer, s3-7 inlined push constants, s8/s9 workgroup id x/y, s10 tg_size) matches these rules exactly.

## 1. SGPR order for a compute shader
Built by `declare_shader_args()`, `radv_shader_args.c:518-630`. User SGPRs are loaded from `COMPUTE_USER_DATA_0 + 4*idx` (0xB900, `radv_shader_info.c:1151`). In order:

| # | what | SGPRs | when | written by |
|---|---|---|---|---|
| 1 | scratch ring descriptor | 2 (s0-s1) | always declared | queue preamble, only if scratch is used (§6) |
| 2a | descriptor set pointers | 1 per used set, ascending set number | default | `radv_emit_descriptors_per_stage`, `radv_cmd_buffer.c:992` |
| 2b | pointer to a table of set pointers | 1 | instead of 2a, when sets don't fit (§2) | same function, indirect branch |
| 3 | push constant + dynamic buffer pointer | 1 | only if push constants are loaded and NOT all inlined (§3) | `radv_flush_constants`, `radv_cmd_buffer.c:5715` |
| 4 | inlined push constant words | 1 per word | per the inline mask (§3) | `radv_emit_inline_push_consts`, `radv_cmd_buffer.c:1272` |
| 5 | grid size (gl_NumWorkGroups) | 2 on GFX8 | only if the shader reads NumWorkGroups | `radv_emit_dispatch_packets`, `radv_cmd_buffer.c:12014-12026` |

After the user SGPRs come the hardware-provided ones, not written by SET_SH_REG (`radv_shader_args.c:605-619`):

| what | SGPRs | when | RSRC2 bit |
|---|---|---|---|
| workgroup id x, y, z | 1 each, only the components the shader reads | `uses_block_id[i]` | TGID_X/Y/Z_EN |
| tg_size | 1 | shader reads LocalInvocationIndex or subgroup id/count | TG_SIZE_EN |
| scratch offset | 1 | argument always declared by ACO before GFX11; only meaningful with scratch | SCRATCH_EN |

VGPRs: v0, v1, v2 = local invocation id x, y, z. `TIDIG_COMP_CNT` = 2 if z is read, 1 if y, else 0 (`radv_shader.c:2113-2118`).

Pointer width: set pointers and the push constant pointer are **32-bit** (one SGPR). The shader builds the full address with a constant high half, `address32_hi` (`radv_nir_apply_pipeline_layout.c:40`, `radv_cmd_buffer.h:680-710`). The grid size pointer is 64-bit (2 SGPRs, `global = true`).
- `address32_hi` comes from libdrm (`amdgpu_sw_info_address32_hi`). `RADV_DEBUG=info` prints it (`ac_gpu_info.c:1921`). I expect 0 on Polaris **(unverified)**. Read it once on your own card.
- Consequence for the replay: any buffer you point a 32-bit SGPR at (a copied descriptor set, a push constant block) must live in the 32-bit VA range: `amdgpu_va_range_alloc(..., AMDGPU_VA_RANGE_32_BIT)`.

## 2. Descriptor sets: direct or indirect
`radv_declare_shader_args()`, `radv_shader_args.c:876-912`:
```
available = 16                              (compute; 32 only for GFX9+ graphics)
used      = SGPRs counted without sets/push constants   (2 ring + 2 if grid size is read)
if loads_push_constants: used += 1
remaining = available - used
if force_indirect_desc_sets or remaining < number_of_used_sets:
    indirect: ONE SGPR, remaining -= 1
else:
    direct: one SGPR per used set, remaining -= number_of_used_sets
```
- "Used sets" = sets the shader actually references (`desc_set_used_mask`, `radv_shader_info.c:20, 293`), not all sets in the layout.
- Indirect: the SGPR points to a table of 32-bit set addresses, entry `set * 4` (`radv_nir_apply_pipeline_layout.c:44-56`). llama.cpp pipelines use 1 set, so you should never see this. If a pipeline has it, refuse it at first.
- `force_indirect_desc_sets` is only for separately compiled merged shaders and indirect-bindable pipelines (`radv_shader_info.c:1279`). Not our case.

## 3. Push constants: inlined or pointer
Gathered per load in `gather_push_constant_info()`, `radv_shader_info.c:199-215`:
- A load is inlinable if its offset is a compile-time constant AND its bit size is >= 32 AND it ends within 256 bytes. It then sets bits in `inline_push_constant_mask`, one bit per 4-byte word.
- Any other load (variable offset, 8/16-bit load) sets `can_inline_all_push_constants = false`.
- If the pipeline layout has dynamic buffers: `loads_push_constants = loads_dynamic_offsets = true` (`radv_shader_info.c:1205-1208`).

Decision in `allocate_inline_push_consts()`, `radv_shader_args.c:24-52`, with `n` = number of mask bits:
```
if n <= min(remaining + 1, 32) and can_inline_all and not loads_dynamic_offsets:
    ALL inlined: no pointer SGPR, n SGPRs of values
else:
    pointer SGPR stays; drop the HIGHEST words from the mask until n <= min(remaining, 8);
    the kept words are ALSO passed inline
```
Limits: `AC_MAX_INLINE_PUSH_CONSTS = 32`, `AC_MAX_INLINE_PUSH_CONSTS_WITH_INDIRECT = 8` (`src/amd/common/ac_shader_args.h:14-16`).

Values written (`radv_emit_all_inline_push_consts`, `radv_cmd_buffer.c:5678-5701`):
- Only the words in the mask get an SGPR, in ascending word order. Word `i` = bytes `4*i .. 4*i+3` of the push constant block.
- A push constant the shader never reads gets NO SGPR. So the mapping is per shader, not per layout. Take the mask from the ACO IR args, as you did.

Pointer case (`radv_cmd_buffer.c:5768-5786`): the SGPR points to a fresh upload laid out as
```
[ push constant bytes, size = layout push_constant_size ][ 16 bytes per dynamic buffer descriptor ]
```
Dynamic buffer `idx` sits at `push_constant_size + 16*idx`, with `idx = set.dynamic_offset_start + binding.dynamic_offset_offset` (`radv_nir_apply_pipeline_layout.c:66-70`). Each entry is a normal 16-byte buffer descriptor with `va = range.va + dynamicOffset` (`radv_cmd_buffer.c:7168-7184`).

Worked check, your IQ4 pipeline: used = 2 (ring), +1 for push constants = 3, remaining 13. One set -> 12. Five words <= min(13, 32) and all inlinable -> all inlined, no pointer. Result: s0-1, s2 set, s3-s7 words. Matches.

## 4. What the set pointer points at
Set address = `set->header.va`, inside the descriptor pool's BO (`radv_cmd_buffer.c:976-989`).
Layout of one set (`radv_descriptor_set.c:186-330`):
- Bindings are sorted by binding number (`:180`).
- Two passes by alignment (`:194-204, :283`). Buffers align to 16, images to 32. If every binding is a buffer, they are simply placed in binding order.
- Plain storage/uniform buffer: 16 bytes each (`:242-246`). So with dense bindings of count 1, **binding b is at byte 16*b**.
- `*_DYNAMIC` buffers take 0 bytes in the set; they live behind the push constant pointer (§3).

One 16-byte buffer descriptor (`ac_build_raw_buffer_descriptor`, `src/amd/common/ac_descriptors.c:794-830`):
```
word0 = va (low 32)
word1 = va >> 32 (BASE_ADDRESS_HI), stride 0
word2 = size in bytes (the bound range)
word3 = swizzle XYZW + R32_FLOAT format   -> 0x00027FAC on GFX8
```
`0x27FAC` is the value `raw_bench` uses, and it gave correct results on an RX 470. `RADV_DEBUG=nodynamicbounds` only changes dynamic buffers (size 0xffffffff).

Replay consequence: llama.cpp gives each op its own descriptor set, so record the set VA **per dispatch**. Two ways:
1. Keep RADV's sets alive and reuse their VAs. Zero copy, but the pool must not be reset between record and replay.
2. Copy the `16 * bindings` bytes at record time into your own 32-bit-VA BO. Safer; costs one small BO.

## 5. Registers RADV writes
Per pipeline bind (`radv_emit_compute_shader`, `radv_cmd_buffer.c:1970-1990`):
- `COMPUTE_PGM_LO = va >> 8`. **Only LO is written.** RADV shader code lives in the 32-bit VA range, so HI never changes. If your code BO is elsewhere, write `PGM_HI` too (raw_bench does).
- `COMPUTE_PGM_RSRC1`, `COMPUTE_PGM_RSRC2` from the shader config.
- `COMPUTE_RESOURCE_LIMITS`, from `ac_get_compute_resource_limits` (`radv_pipeline_compute.c:42-57`). I did not read that helper **(unverified)**; raw_bench used 0 and worked.
- `COMPUTE_NUM_THREAD_X/Y/Z` = local size x, y, z.

RSRC2 for compute (`radv_shader.c:1953, 2113-2118`):
```
USER_SGPR = num_user_sgprs   (everything in the first table of §1, ring offsets included)
SCRATCH_EN, TGID_X/Y/Z_EN, TIDIG_COMP_CNT, TG_SIZE_EN, LDS_SIZE
```
RSRC1 SGPR count = max(ACO's count, input SGPRs + 2 + 3) (`radv_shader.c:1939`).

Per dispatch, direct (`radv_cmd_buffer.c:11976-12066`):
- `COMPUTE_START_X/Y/Z` only when a base offset is used; otherwise `FORCE_START_AT_000` in the initiator.
- `DISPATCH_DIRECT x, y, z, initiator`, with the compute shader-type bit.
- Initiator base = `device->dispatch_initiator` = `COMPUTE_SHADER_EN | ORDER_MODE` on GFX7+ (`radv_device.c:1272-1278`). With `FORCE_START_AT_000` that is exactly what raw_bench sends.
- Grid size, if read: 12 bytes (x, y, z) uploaded, 64-bit pointer in 2 SGPRs.

Polaris is NOT affected by these workarounds (`src/amd/common/ac_gpu_info.c:1283-1297`):
- threadgroup bug on the compute queue: Iceland and Tonga only.
- CS regalloc hang: GFX6, Bonaire, Kabini only.
- 32-byte indirect alignment: GFX7 only.

## 6. Scratch (refuse at first)
If a shader spills, RSRC2 has `SCRATCH_EN`, and it needs (`radv_queue.c:506-542`):
- `COMPUTE_USER_DATA_0/1` (s0-s1) = scratch buffer descriptor (va low, then BASE_ADDRESS_HI with SWIZZLE_ENABLE).
- `COMPUTE_TMPRING_SIZE` = waves and wave size in 1024-dword units.
None of llama.cpp's kernels should spill. Check `SCRATCH_EN` (or the "Scratch" stat from pipeline executable properties) and refuse those pipelines until needed.

## 7. Per-pipeline record: what to capture
From pipeline creation: code bytes, RSRC1, RSRC2, local size, inline push constant mask, pointer-or-inline flag, used-set mask, grid-size flag.
Per dispatch: pipeline id, set VA (or the copied descriptors), push constant bytes, grid x/y/z.
Sanity rule: `USER_SGPR` in RSRC2 must equal 2 + sets (or 1 if indirect) + pointer (0/1) + inlined words + (2 if grid size). If it doesn't, the capture is wrong.

## 8. Barrier, for the replay IB
RADV on GFX8 adds an L2 writeback + invalidate to every storage-write -> storage-read barrier (`radv_cmd_buffer.c:6547-6551, 6606-6618, 6716-6730`; emission `radv_cs.c:515-518`). Measured on an RX 470, marginal wall per dispatch: 4.9-5.5 µs with it, 1.2-1.45 µs without (`results/dispatch_cost.md`, `results/light_barrier.txt`).
The lighter sync is only proven on a one-wave, one-buffer test. Keep the full sync as the default in the replay, and make the light one a switch until multi-workgroup, multi-CU producer/consumer tests and logits-vs-Vulkan pass.
