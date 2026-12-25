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
SMOKE coh raw graphics all: A[0]=2 A[4095]=4097 (want 2 4097), 0 wrong -> PASS, wall 342.0 us
SMOKE coh raw graphics split: A[0]=2 A[4095]=4097 (want 2 4097), 0 wrong -> PASS, wall 320.7 us
SMOKE coh raw compute all: A[0]=2 A[4095]=4097 (want 2 4097), 0 wrong -> PASS, wall 314.0 us
SMOKE coh raw compute split: A[0]=2 A[4095]=4097 (want 2 4097), 0 wrong -> PASS, wall 322.5 us

## Vulkan (RADV)
# vk: AMD Radeon RX 470 Graphics (RADV POLARIS10), PCI bus 07, maxComputeWorkGroupCount.x 4294967295
# vk buffers: memory type 2, GTT (system RAM, reached over the riser), heap 3917 MB
# vk shader: coh.spv (896 bytes)
# reps 10 (+1 warmup), 64 steps per submit, fence timeout 5 s
| path | queue | sync | CUs | n uints | steps | wall us/step | bad reps | bad elements | result |
|---|---|---|---|---|---|---|---|---|---|
| vk | compute | barrier | all | 2048 | 64 | 50.03 | 0/10 | 0 | OK |
| vk | compute | barrier | all | 4096 | 64 | 96.21 | 0/10 | 0 | OK |
| vk | compute | barrier | all | 8192 | 64 | 190.01 | 0/10 | 0 | OK |
| vk | compute | barrier | all | 16384 | 64 | 374.45 | 0/10 | 0 | OK |
| vk | compute | barrier | all | 65536 | 64 | 1483.21 | 0/10 | 0 | OK |
| vk | compute | barrier | all | 524288 | 64 | 8843.90 | 0/10 | 0 | OK |
| vk | compute | barrier | all | 2097152 | 64 | 31006.01 | 0/10 | 0 | OK |
| vk | compute | light | all | 2048 | 64 | 7.07 | 0/10 | 0 | OK |
| vk | compute | light | all | 4096 | 64 | 7.49 | 0/10 | 0 | OK |
| vk | compute | light | all | 8192 | 64 | 9.82 | 0/10 | 0 | OK |
| vk | compute | light | all | 16384 | 64 | 14.81 | 0/10 | 0 | OK |
| vk | compute | light | all | 65536 | 64 | 57.50 | 0/10 | 0 | OK |
| vk | compute | light | all | 524288 | 64 | 6524.75 | 0/10 | 0 | OK |
| vk | compute | light | all | 2097152 | 64 | 28706.52 | 0/10 | 0 | OK |
| vk | compute | none | all | 2048 | 64 | 5.81 | 10/10 | 40960 | MISMATCH (unsafe mode, expected) |
| vk | compute | none | all | 4096 | 64 | 7.07 | 10/10 | 81920 | MISMATCH (unsafe mode, expected) |
| vk | compute | none | all | 8192 | 64 | 9.99 | 10/10 | 163840 | MISMATCH (unsafe mode, expected) |
| vk | compute | none | all | 16384 | 64 | 16.80 | 10/10 | 327680 | MISMATCH (unsafe mode, expected) |
| vk | compute | none | all | 65536 | 64 | 58.91 | 10/10 | 847552 | MISMATCH (unsafe mode, expected) |
| vk | compute | none | all | 524288 | 64 | 6554.73 | 10/10 | 1188752 | MISMATCH (unsafe mode, expected) |
| vk | compute | none | all | 2097152 | 64 | 28713.83 | 10/10 | 1159808 | MISMATCH (unsafe mode, expected) |
| vk | graphics | barrier | all | 2048 | 64 | 50.01 | 0/10 | 0 | OK |
| vk | graphics | barrier | all | 4096 | 64 | 95.85 | 0/10 | 0 | OK |
| vk | graphics | barrier | all | 8192 | 64 | 189.17 | 0/10 | 0 | OK |
| vk | graphics | barrier | all | 16384 | 64 | 374.54 | 0/10 | 0 | OK |
| vk | graphics | barrier | all | 65536 | 64 | 1482.42 | 0/10 | 0 | OK |
| vk | graphics | barrier | all | 524288 | 64 | 8841.22 | 0/10 | 0 | OK |
| vk | graphics | barrier | all | 2097152 | 64 | 31072.13 | 0/10 | 0 | OK |
| vk | graphics | light | all | 2048 | 64 | 6.63 | 0/10 | 0 | OK |
| vk | graphics | light | all | 4096 | 64 | 7.52 | 0/10 | 0 | OK |
| vk | graphics | light | all | 8192 | 64 | 8.48 | 0/10 | 0 | OK |
| vk | graphics | light | all | 16384 | 64 | 13.38 | 0/10 | 0 | OK |
| vk | graphics | light | all | 65536 | 64 | 43.53 | 0/10 | 0 | OK |
| vk | graphics | light | all | 524288 | 64 | 6534.04 | 0/10 | 0 | OK |
| vk | graphics | light | all | 2097152 | 64 | 28771.16 | 0/10 | 0 | OK |
| vk | graphics | none | all | 2048 | 64 | 6.15 | 10/10 | 40960 | MISMATCH (unsafe mode, expected) |
| vk | graphics | none | all | 4096 | 64 | 6.56 | 10/10 | 81920 | MISMATCH (unsafe mode, expected) |
| vk | graphics | none | all | 8192 | 64 | 9.18 | 10/10 | 163840 | MISMATCH (unsafe mode, expected) |
| vk | graphics | none | all | 16384 | 64 | 14.92 | 10/10 | 327680 | MISMATCH (unsafe mode, expected) |
| vk | graphics | none | all | 65536 | 64 | 42.26 | 10/10 | 1022928 | MISMATCH (unsafe mode, expected) |
| vk | graphics | none | all | 524288 | 64 | 6544.03 | 10/10 | 1187632 | MISMATCH (unsafe mode, expected) |
| vk | graphics | none | all | 2097152 | 64 | 28725.24 | 10/10 | 1148928 | MISMATCH (unsafe mode, expected) |

## raw PM4
# raw: 0000:07:00.0 (/dev/dri/renderD134), asic 0x67df, family VI, 32 CUs, drm 3.61, shader 52 bytes
# CU sets: active 000001fe 000001fe 000001fe 000001fe
#          P      000000aa 000000aa 000000aa 000000aa
#          Q      00000154 00000154 00000154 00000154   split modes ON
# raw buffers: GTT (system RAM, reached over the riser)
# reps 10 (+1 warmup), 64 steps per submit, fence timeout 5 s
| path | queue | sync | CUs | n uints | steps | wall us/step | bad reps | bad elements | result |
|---|---|---|---|---|---|---|---|---|---|
| raw | graphics | full | all | 2048 | 64 | 5.36 | 0/10 | 0 | OK |
| raw | graphics | full | all | 4096 | 64 | 6.01 | 0/10 | 0 | OK |
| raw | graphics | full | all | 8192 | 64 | 8.47 | 0/10 | 0 | OK |
| raw | graphics | full | all | 16384 | 64 | 12.88 | 0/10 | 0 | OK |
| raw | graphics | full | all | 65536 | 64 | 53.75 | 0/10 | 0 | OK |
| raw | graphics | full | all | 524288 | 64 | 6536.41 | 0/10 | 0 | OK |
| raw | graphics | full | all | 2097152 | 64 | 28756.06 | 0/10 | 0 | OK |
| raw | graphics | full | split | 2048 | 64 | 4.74 | 0/10 | 0 | OK |
| raw | graphics | full | split | 4096 | 64 | 5.57 | 0/10 | 0 | OK |
| raw | graphics | full | split | 8192 | 64 | 8.27 | 0/10 | 0 | OK |
| raw | graphics | full | split | 16384 | 64 | 12.61 | 0/10 | 0 | OK |
| raw | graphics | full | split | 65536 | 64 | 54.32 | 0/10 | 0 | OK |
| raw | graphics | full | split | 524288 | 64 | 6521.91 | 0/10 | 0 | OK |
| raw | graphics | full | split | 2097152 | 64 | 28972.93 | 0/10 | 0 | OK |
| raw | graphics | pf | all | 2048 | 64 | 5.30 | 10/10 | 40960 | MISMATCH (unsafe mode, expected) |
| raw | graphics | pf | all | 4096 | 64 | 5.98 | 10/10 | 81920 | MISMATCH (unsafe mode, expected) |
| raw | graphics | pf | all | 8192 | 64 | 7.06 | 10/10 | 163840 | MISMATCH (unsafe mode, expected) |
| raw | graphics | pf | all | 16384 | 64 | 12.31 | 10/10 | 327680 | MISMATCH (unsafe mode, expected) |
| raw | graphics | pf | all | 65536 | 64 | 54.80 | 0/10 | 0 | OK |
| raw | graphics | pf | all | 524288 | 64 | 6535.43 | 0/10 | 0 | OK |
| raw | graphics | pf | all | 2097152 | 64 | 28760.47 | 0/10 | 0 | OK |
| raw | graphics | pf | split | 2048 | 64 | 5.46 | 10/10 | 40960 | MISMATCH (unsafe mode, expected) |
| raw | graphics | pf | split | 4096 | 64 | 5.91 | 10/10 | 81920 | MISMATCH (unsafe mode, expected) |
| raw | graphics | pf | split | 8192 | 64 | 8.17 | 10/10 | 163840 | MISMATCH (unsafe mode, expected) |
| raw | graphics | pf | split | 16384 | 64 | 12.78 | 10/10 | 327680 | MISMATCH (unsafe mode, expected) |
| raw | graphics | pf | split | 65536 | 64 | 54.86 | 6/10 | 20864 | MISMATCH (unsafe mode, expected) |
| raw | graphics | pf | split | 524288 | 64 | 6522.12 | 0/10 | 0 | OK |
| raw | graphics | pf | split | 2097152 | 64 | 28936.35 | 0/10 | 0 | OK |
| raw | graphics | none | all | 2048 | 64 | 4.70 | 10/10 | 40960 | MISMATCH (unsafe mode, expected) |
| raw | graphics | none | all | 4096 | 64 | 5.44 | 10/10 | 81920 | MISMATCH (unsafe mode, expected) |
| raw | graphics | none | all | 8192 | 64 | 8.77 | 10/10 | 163840 | MISMATCH (unsafe mode, expected) |
| raw | graphics | none | all | 16384 | 64 | 14.27 | 10/10 | 327680 | MISMATCH (unsafe mode, expected) |
| raw | graphics | none | all | 65536 | 64 | 55.44 | 10/10 | 961648 | MISMATCH (unsafe mode, expected) |
| raw | graphics | none | all | 524288 | 64 | 6547.10 | 10/10 | 1191440 | MISMATCH (unsafe mode, expected) |
| raw | graphics | none | all | 2097152 | 64 | 28732.38 | 10/10 | 1138896 | MISMATCH (unsafe mode, expected) |
| raw | compute | full | all | 2048 | 64 | 6.94 | 0/10 | 0 | OK |
| raw | compute | full | all | 4096 | 64 | 6.25 | 0/10 | 0 | OK |
| raw | compute | full | all | 8192 | 64 | 8.63 | 0/10 | 0 | OK |
| raw | compute | full | all | 16384 | 64 | 13.27 | 0/10 | 0 | OK |
| raw | compute | full | all | 65536 | 64 | 52.78 | 0/10 | 0 | OK |
| raw | compute | full | all | 524288 | 64 | 6527.58 | 0/10 | 0 | OK |
| raw | compute | full | all | 2097152 | 64 | 28716.65 | 0/10 | 0 | OK |
| raw | compute | full | split | 2048 | 64 | 5.88 | 0/10 | 0 | OK |
| raw | compute | full | split | 4096 | 64 | 6.79 | 0/10 | 0 | OK |
| raw | compute | full | split | 8192 | 64 | 9.06 | 0/10 | 0 | OK |
| raw | compute | full | split | 16384 | 64 | 14.00 | 0/10 | 0 | OK |
| raw | compute | full | split | 65536 | 64 | 54.12 | 0/10 | 0 | OK |
| raw | compute | full | split | 524288 | 64 | 6499.09 | 0/10 | 0 | OK |
| raw | compute | full | split | 2097152 | 64 | 28720.10 | 0/10 | 0 | OK |
| raw | compute | pf | all | 2048 | 64 | 5.47 | 10/10 | 40960 | MISMATCH (unsafe mode, expected) |
| raw | compute | pf | all | 4096 | 64 | 5.35 | 10/10 | 81920 | MISMATCH (unsafe mode, expected) |
| raw | compute | pf | all | 8192 | 64 | 8.40 | 10/10 | 163840 | MISMATCH (unsafe mode, expected) |
| raw | compute | pf | all | 16384 | 64 | 13.27 | 10/10 | 327680 | MISMATCH (unsafe mode, expected) |
| raw | compute | pf | all | 65536 | 64 | 53.74 | 0/10 | 0 | OK |
| raw | compute | pf | all | 524288 | 64 | 6528.59 | 0/10 | 0 | OK |
| raw | compute | pf | all | 2097152 | 64 | 28717.55 | 0/10 | 0 | OK |
| raw | compute | pf | split | 2048 | 64 | 5.34 | 10/10 | 40960 | MISMATCH (unsafe mode, expected) |
| raw | compute | pf | split | 4096 | 64 | 6.26 | 10/10 | 81920 | MISMATCH (unsafe mode, expected) |
| raw | compute | pf | split | 8192 | 64 | 8.75 | 10/10 | 163840 | MISMATCH (unsafe mode, expected) |
| raw | compute | pf | split | 16384 | 64 | 13.64 | 10/10 | 327680 | MISMATCH (unsafe mode, expected) |
| raw | compute | pf | split | 65536 | 64 | 53.96 | 6/10 | 4992 | MISMATCH (unsafe mode, expected) |
| raw | compute | pf | split | 524288 | 64 | 6499.92 | 0/10 | 0 | OK |
| raw | compute | pf | split | 2097152 | 64 | 28710.88 | 0/10 | 0 | OK |
| raw | compute | none | all | 2048 | 64 | 4.90 | 10/10 | 40960 | MISMATCH (unsafe mode, expected) |
| raw | compute | none | all | 4096 | 64 | 6.31 | 10/10 | 81920 | MISMATCH (unsafe mode, expected) |
| raw | compute | none | all | 8192 | 64 | 9.56 | 10/10 | 163840 | MISMATCH (unsafe mode, expected) |
| raw | compute | none | all | 16384 | 64 | 15.47 | 10/10 | 327680 | MISMATCH (unsafe mode, expected) |
| raw | compute | none | all | 65536 | 64 | 56.75 | 10/10 | 904608 | MISMATCH (unsafe mode, expected) |
| raw | compute | none | all | 524288 | 64 | 6550.68 | 10/10 | 1186000 | MISMATCH (unsafe mode, expected) |
| raw | compute | none | all | 2097152 | 64 | 28725.49 | 10/10 | 1146064 | MISMATCH (unsafe mode, expected) |
