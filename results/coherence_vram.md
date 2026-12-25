# Neolite coherence test: PCI bus 07, 2026-12-22
kernel 6.12.118+deb13-amd64; mesa-vulkan-drivers 25.0.7-2+deb13u1

## smoke
# vk: AMD Radeon RX 470 Graphics (RADV POLARIS10), PCI bus 07, maxComputeWorkGroupCount.x 4294967295
# vk buffers: memory type 2, GTT (system RAM, reached over the riser), heap 3917 MB
# vk shader: coh.spv (896 bytes)
SMOKE coh vk compute: A[0]=2 A[4095]=4097 (want 2 4097), 0 wrong -> PASS
SMOKE coh vk graphics: A[0]=2 A[4095]=4097 (want 2 4097), 0 wrong -> PASS
# raw: 0000:07:00.0 (/dev/dri/renderD134), asic 0x67df, family VI, 32 CUs, drm 3.61, shader 52 bytes
# CU sets: active 000001fe 000001fe 000001fe 000001fe
#          P      000000aa 000000aa 000000aa 000000aa
#          Q      00000154 00000154 00000154 00000154   split modes ON
# raw buffers: GTT (system RAM, reached over the riser)
SMOKE coh raw graphics all: A[0]=2 A[4095]=4097 (want 2 4097), 0 wrong -> PASS, wall 230.1 us
SMOKE coh raw graphics split: A[0]=2 A[4095]=4097 (want 2 4097), 0 wrong -> PASS, wall 249.0 us
SMOKE coh raw compute all: A[0]=2 A[4095]=4097 (want 2 4097), 0 wrong -> PASS, wall 216.0 us
SMOKE coh raw compute split: A[0]=2 A[4095]=4097 (want 2 4097), 0 wrong -> PASS, wall 214.4 us

## Vulkan (RADV)
# vk: AMD Radeon RX 470 Graphics (RADV POLARIS10), PCI bus 07, maxComputeWorkGroupCount.x 4294967295
# vk buffers: memory type 3, VRAM (CPU-visible), heap 256 MB
# vk shader: coh.spv (896 bytes)
# reps 10 (+1 warmup), 64 steps per submit, fence timeout 5 s
| path | queue | sync | CUs | n uints | steps | wall us/step | bad reps | bad elements | result |
|---|---|---|---|---|---|---|---|---|---|
| vk | compute | barrier | all | 2048 | 64 | 7.55 | 0/10 | 0 | OK |
| vk | compute | barrier | all | 4096 | 64 | 8.03 | 0/10 | 0 | OK |
| vk | compute | barrier | all | 8192 | 64 | 8.65 | 0/10 | 0 | OK |
| vk | compute | barrier | all | 16384 | 64 | 10.26 | 0/10 | 0 | OK |
| vk | compute | barrier | all | 65536 | 64 | 22.10 | 0/10 | 0 | OK |
| vk | compute | barrier | all | 524288 | 64 | 138.89 | 0/10 | 0 | OK |
| vk | compute | barrier | all | 2097152 | 64 | 263.56 | 0/10 | 0 | OK |
| vk | compute | light | all | 2048 | 64 | 7.99 | 0/10 | 0 | OK |
| vk | compute | light | all | 4096 | 64 | 7.38 | 0/10 | 0 | OK |
| vk | compute | light | all | 8192 | 64 | 7.97 | 0/10 | 0 | OK |
| vk | compute | light | all | 16384 | 64 | 8.81 | 0/10 | 0 | OK |
| vk | compute | light | all | 65536 | 64 | 9.10 | 0/10 | 0 | OK |
| vk | compute | light | all | 524288 | 64 | 112.64 | 0/10 | 0 | OK |
| vk | compute | light | all | 2097152 | 64 | 261.27 | 0/10 | 0 | OK |
| vk | compute | none | all | 2048 | 64 | 5.21 | 10/10 | 40960 | MISMATCH (unsafe mode, expected) |
| vk | compute | none | all | 4096 | 64 | 5.70 | 10/10 | 81920 | MISMATCH (unsafe mode, expected) |
| vk | compute | none | all | 8192 | 64 | 5.62 | 10/10 | 163840 | MISMATCH (unsafe mode, expected) |
| vk | compute | none | all | 16384 | 64 | 6.63 | 10/10 | 327680 | MISMATCH (unsafe mode, expected) |
| vk | compute | none | all | 65536 | 64 | 8.18 | 10/10 | 69760 | MISMATCH (unsafe mode, expected) |
| vk | compute | none | all | 524288 | 64 | 114.14 | 10/10 | 1054688 | MISMATCH (unsafe mode, expected) |
| vk | compute | none | all | 2097152 | 64 | 257.89 | 10/10 | 986112 | MISMATCH (unsafe mode, expected) |
| vk | graphics | barrier | all | 2048 | 64 | 8.42 | 0/10 | 0 | OK |
| vk | graphics | barrier | all | 4096 | 64 | 8.55 | 0/10 | 0 | OK |
| vk | graphics | barrier | all | 8192 | 64 | 9.01 | 0/10 | 0 | OK |
| vk | graphics | barrier | all | 16384 | 64 | 10.35 | 0/10 | 0 | OK |
| vk | graphics | barrier | all | 65536 | 64 | 21.62 | 0/10 | 0 | OK |
| vk | graphics | barrier | all | 524288 | 64 | 138.41 | 0/10 | 0 | OK |
| vk | graphics | barrier | all | 2097152 | 64 | 242.92 | 0/10 | 0 | OK |
| vk | graphics | light | all | 2048 | 64 | 8.26 | 0/10 | 0 | OK |
| vk | graphics | light | all | 4096 | 64 | 6.08 | 0/10 | 0 | OK |
| vk | graphics | light | all | 8192 | 64 | 6.17 | 0/10 | 0 | OK |
| vk | graphics | light | all | 16384 | 64 | 6.47 | 0/10 | 0 | OK |
| vk | graphics | light | all | 65536 | 64 | 7.43 | 0/10 | 0 | OK |
| vk | graphics | light | all | 524288 | 64 | 109.45 | 0/10 | 0 | OK |
| vk | graphics | light | all | 2097152 | 64 | 241.40 | 0/10 | 0 | OK |
| vk | graphics | none | all | 2048 | 64 | 4.10 | 10/10 | 40960 | MISMATCH (unsafe mode, expected) |
| vk | graphics | none | all | 4096 | 64 | 3.58 | 10/10 | 81920 | MISMATCH (unsafe mode, expected) |
| vk | graphics | none | all | 8192 | 64 | 3.94 | 10/10 | 163840 | MISMATCH (unsafe mode, expected) |
| vk | graphics | none | all | 16384 | 64 | 4.21 | 10/10 | 327680 | MISMATCH (unsafe mode, expected) |
| vk | graphics | none | all | 65536 | 64 | 5.00 | 10/10 | 1027216 | MISMATCH (unsafe mode, expected) |
| vk | graphics | none | all | 524288 | 64 | 112.47 | 10/10 | 1152064 | MISMATCH (unsafe mode, expected) |
| vk | graphics | none | all | 2097152 | 64 | 240.58 | 10/10 | 1185536 | MISMATCH (unsafe mode, expected) |

## raw PM4
# raw: 0000:07:00.0 (/dev/dri/renderD134), asic 0x67df, family VI, 32 CUs, drm 3.61, shader 52 bytes
# CU sets: active 000001fe 000001fe 000001fe 000001fe
#          P      000000aa 000000aa 000000aa 000000aa
#          Q      00000154 00000154 00000154 00000154   split modes ON
# raw buffers: VRAM (CPU-visible)
# reps 10 (+1 warmup), 64 steps per submit, fence timeout 5 s
| path | queue | sync | CUs | n uints | steps | wall us/step | bad reps | bad elements | result |
|---|---|---|---|---|---|---|---|---|---|
| raw | graphics | full | all | 2048 | 64 | 4.42 | 0/10 | 0 | OK |
| raw | graphics | full | all | 4096 | 64 | 4.02 | 0/10 | 0 | OK |
| raw | graphics | full | all | 8192 | 64 | 4.05 | 0/10 | 0 | OK |
| raw | graphics | full | all | 16384 | 64 | 4.38 | 0/10 | 0 | OK |
| raw | graphics | full | all | 65536 | 64 | 5.78 | 0/10 | 0 | OK |
| raw | graphics | full | all | 524288 | 64 | 109.46 | 0/10 | 0 | OK |
| raw | graphics | full | all | 2097152 | 64 | 240.45 | 0/10 | 0 | OK |
| raw | graphics | full | split | 2048 | 64 | 6.28 | 0/10 | 0 | OK |
| raw | graphics | full | split | 4096 | 64 | 6.19 | 0/10 | 0 | OK |
| raw | graphics | full | split | 8192 | 64 | 5.58 | 0/10 | 0 | OK |
| raw | graphics | full | split | 16384 | 64 | 6.76 | 0/10 | 0 | OK |
| raw | graphics | full | split | 65536 | 64 | 6.55 | 0/10 | 0 | OK |
| raw | graphics | full | split | 524288 | 64 | 109.57 | 0/10 | 0 | OK |
| raw | graphics | full | split | 2097152 | 64 | 240.97 | 0/10 | 0 | OK |
| raw | graphics | pf | all | 2048 | 64 | 4.90 | 10/10 | 40960 | MISMATCH (unsafe mode, expected) |
| raw | graphics | pf | all | 4096 | 64 | 4.54 | 10/10 | 81920 | MISMATCH (unsafe mode, expected) |
| raw | graphics | pf | all | 8192 | 64 | 5.06 | 10/10 | 163840 | MISMATCH (unsafe mode, expected) |
| raw | graphics | pf | all | 16384 | 64 | 5.60 | 10/10 | 327680 | MISMATCH (unsafe mode, expected) |
| raw | graphics | pf | all | 65536 | 64 | 5.97 | 0/10 | 0 | OK |
| raw | graphics | pf | all | 524288 | 64 | 110.11 | 0/10 | 0 | OK |
| raw | graphics | pf | all | 2097152 | 64 | 238.26 | 0/10 | 0 | OK |
| raw | graphics | pf | split | 2048 | 64 | 5.53 | 10/10 | 40960 | MISMATCH (unsafe mode, expected) |
| raw | graphics | pf | split | 4096 | 64 | 4.92 | 10/10 | 81920 | MISMATCH (unsafe mode, expected) |
| raw | graphics | pf | split | 8192 | 64 | 4.76 | 10/10 | 163840 | MISMATCH (unsafe mode, expected) |
| raw | graphics | pf | split | 16384 | 64 | 4.91 | 10/10 | 327680 | MISMATCH (unsafe mode, expected) |
| raw | graphics | pf | split | 65536 | 64 | 6.13 | 0/10 | 0 | OK |
| raw | graphics | pf | split | 524288 | 64 | 109.53 | 0/10 | 0 | OK |
| raw | graphics | pf | split | 2097152 | 64 | 241.13 | 0/10 | 0 | OK |
| raw | graphics | none | all | 2048 | 64 | 4.36 | 10/10 | 40960 | MISMATCH (unsafe mode, expected) |
| raw | graphics | none | all | 4096 | 64 | 4.16 | 10/10 | 81920 | MISMATCH (unsafe mode, expected) |
| raw | graphics | none | all | 8192 | 64 | 4.04 | 10/10 | 163840 | MISMATCH (unsafe mode, expected) |
| raw | graphics | none | all | 16384 | 64 | 4.39 | 10/10 | 327680 | MISMATCH (unsafe mode, expected) |
| raw | graphics | none | all | 65536 | 64 | 5.43 | 10/10 | 1043744 | MISMATCH (unsafe mode, expected) |
| raw | graphics | none | all | 524288 | 64 | 113.57 | 10/10 | 1127744 | MISMATCH (unsafe mode, expected) |
| raw | graphics | none | all | 2097152 | 64 | 237.75 | 10/10 | 1168224 | MISMATCH (unsafe mode, expected) |
| raw | compute | full | all | 2048 | 64 | 7.64 | 0/10 | 0 | OK |
| raw | compute | full | all | 4096 | 64 | 7.04 | 0/10 | 0 | OK |
| raw | compute | full | all | 8192 | 64 | 6.87 | 0/10 | 0 | OK |
| raw | compute | full | all | 16384 | 64 | 8.02 | 0/10 | 0 | OK |
| raw | compute | full | all | 65536 | 64 | 9.35 | 0/10 | 0 | OK |
| raw | compute | full | all | 524288 | 64 | 111.75 | 0/10 | 0 | OK |
| raw | compute | full | all | 2097152 | 64 | 259.36 | 0/10 | 0 | OK |
| raw | compute | full | split | 2048 | 64 | 7.73 | 0/10 | 0 | OK |
| raw | compute | full | split | 4096 | 64 | 7.36 | 0/10 | 0 | OK |
| raw | compute | full | split | 8192 | 64 | 6.72 | 0/10 | 0 | OK |
| raw | compute | full | split | 16384 | 64 | 8.49 | 0/10 | 0 | OK |
| raw | compute | full | split | 65536 | 64 | 9.22 | 0/10 | 0 | OK |
| raw | compute | full | split | 524288 | 64 | 111.93 | 0/10 | 0 | OK |
| raw | compute | full | split | 2097152 | 64 | 258.35 | 0/10 | 0 | OK |
| raw | compute | pf | all | 2048 | 64 | 6.63 | 10/10 | 40960 | MISMATCH (unsafe mode, expected) |
| raw | compute | pf | all | 4096 | 64 | 5.79 | 10/10 | 81920 | MISMATCH (unsafe mode, expected) |
| raw | compute | pf | all | 8192 | 64 | 5.84 | 10/10 | 163840 | MISMATCH (unsafe mode, expected) |
| raw | compute | pf | all | 16384 | 64 | 7.52 | 10/10 | 327680 | MISMATCH (unsafe mode, expected) |
| raw | compute | pf | all | 65536 | 64 | 8.59 | 0/10 | 0 | OK |
| raw | compute | pf | all | 524288 | 64 | 111.27 | 0/10 | 0 | OK |
| raw | compute | pf | all | 2097152 | 64 | 255.96 | 0/10 | 0 | OK |
| raw | compute | pf | split | 2048 | 64 | 6.31 | 10/10 | 40960 | MISMATCH (unsafe mode, expected) |
| raw | compute | pf | split | 4096 | 64 | 6.16 | 10/10 | 81920 | MISMATCH (unsafe mode, expected) |
| raw | compute | pf | split | 8192 | 64 | 6.69 | 10/10 | 163840 | MISMATCH (unsafe mode, expected) |
| raw | compute | pf | split | 16384 | 64 | 5.97 | 10/10 | 327680 | MISMATCH (unsafe mode, expected) |
| raw | compute | pf | split | 65536 | 64 | 8.63 | 0/10 | 0 | OK |
| raw | compute | pf | split | 524288 | 64 | 111.60 | 0/10 | 0 | OK |
| raw | compute | pf | split | 2097152 | 64 | 255.44 | 0/10 | 0 | OK |
| raw | compute | none | all | 2048 | 64 | 5.89 | 10/10 | 40960 | MISMATCH (unsafe mode, expected) |
| raw | compute | none | all | 4096 | 64 | 5.14 | 10/10 | 81920 | MISMATCH (unsafe mode, expected) |
| raw | compute | none | all | 8192 | 64 | 5.08 | 10/10 | 163840 | MISMATCH (unsafe mode, expected) |
| raw | compute | none | all | 16384 | 64 | 6.08 | 10/10 | 327680 | MISMATCH (unsafe mode, expected) |
| raw | compute | none | all | 65536 | 64 | 7.98 | 10/10 | 60192 | MISMATCH (unsafe mode, expected) |
| raw | compute | none | all | 524288 | 64 | 112.90 | 10/10 | 1045984 | MISMATCH (unsafe mode, expected) |
| raw | compute | none | all | 2097152 | 64 | 257.71 | 10/10 | 979008 | MISMATCH (unsafe mode, expected) |
