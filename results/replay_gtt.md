# Neolite replay test: PCI bus 07, 2026-12-22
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
SMOKE coh raw graphics all: A[0]=2 A[4095]=4097 (want 2 4097), 0 wrong -> PASS, wall 237.7 us
SMOKE coh raw graphics split: A[0]=2 A[4095]=4097 (want 2 4097), 0 wrong -> PASS, wall 212.6 us
SMOKE coh raw compute all: A[0]=2 A[4095]=4097 (want 2 4097), 0 wrong -> PASS, wall 379.5 us
SMOKE coh raw compute split: A[0]=2 A[4095]=4097 (want 2 4097), 0 wrong -> PASS, wall 359.0 us

## Vulkan (RADV)
# vk: AMD Radeon RX 470 Graphics (RADV POLARIS10), PCI bus 07, maxComputeWorkGroupCount.x 4294967295
# vk buffers: memory type 2, GTT (system RAM, reached over the riser), heap 3917 MB
# vk shader: coh.spv (896 bytes)
# replay on vk compute queue: 50 tokens (+1 warmup) per row, median per token, fence timeout 5 s
| path | sync | per token | n uints | dispatches/token | CPU prep us | submit+GPU us | total us/token | us/dispatch | bad tokens |
|---|---|---|---|---|---|---|---|---|---|
| vk | barrier | record each | 4096 | 100 | 85.3 | 9426.1 | 9512.5 | 95.125 | 0/50 |
| vk | barrier | prerecorded | 4096 | 100 | 0.2 | 9431.3 | 9431.5 | 94.315 | 0/50 |
| vk | light | record each | 4096 | 100 | 44.2 | 526.7 | 580.3 | 5.803 | 0/50 |
| vk | light | prerecorded | 4096 | 100 | 0.0 | 513.0 | 513.1 | 5.131 | 0/50 |
| vk | barrier | record each | 4096 | 500 | 329.1 | 45575.4 | 45905.7 | 91.811 | 0/50 |
| vk | barrier | prerecorded | 4096 | 500 | 0.2 | 45566.6 | 45566.7 | 91.133 | 0/50 |
| vk | light | record each | 4096 | 500 | 315.7 | 1143.7 | 1377.1 | 2.754 | 0/50 |
| vk | light | prerecorded | 4096 | 500 | 0.1 | 1067.4 | 1067.5 | 2.135 | 0/50 |
| vk | barrier | record each | 4096 | 1000 | 632.1 | 90701.2 | 91333.5 | 91.334 | 0/50 |
| vk | barrier | prerecorded | 4096 | 1000 | 0.2 | 90711.2 | 90711.3 | 90.711 | 0/50 |
| vk | light | record each | 4096 | 1000 | 623.9 | 1835.9 | 2461.6 | 2.462 | 0/50 |
| vk | light | prerecorded | 4096 | 1000 | 0.2 | 1830.2 | 1830.3 | 1.830 | 0/50 |
| vk | barrier | record each | 4096 | 2000 | 1235.0 | 180727.3 | 181968.3 | 90.984 | 0/50 |
| vk | barrier | prerecorded | 4096 | 2000 | 0.2 | 180731.5 | 180731.7 | 90.366 | 0/50 |
| vk | light | record each | 4096 | 2000 | 1223.2 | 3165.3 | 4390.1 | 2.195 | 0/50 |
| vk | light | prerecorded | 4096 | 2000 | 0.2 | 3158.2 | 3158.4 | 1.579 | 0/50 |

## raw PM4
# raw: 0000:07:00.0 (/dev/dri/renderD134), asic 0x67df, family VI, 32 CUs, drm 3.61, shader 52 bytes
# CU sets: active 000001fe 000001fe 000001fe 000001fe
#          P      000000aa 000000aa 000000aa 000000aa
#          Q      00000154 00000154 00000154 00000154   split modes ON
# raw buffers: GTT (system RAM, reached over the riser)
# replay on raw compute ring: 50 tokens (+1 warmup) per row, median per token, fence timeout 5 s
| path | sync | per token | n uints | dispatches/token | CPU prep us | submit+GPU us | total us/token | us/dispatch | bad tokens |
|---|---|---|---|---|---|---|---|---|---|
| raw | full | rebuild IB | 4096 | 100 | 10.4 | 452.7 | 463.1 | 4.631 | 0/50 |
| raw | full | replay IB | 4096 | 100 | 1.7 | 450.9 | 452.5 | 4.525 | 0/50 |
| raw | full | rebuild IB | 4096 | 500 | 47.8 | 1019.1 | 1066.9 | 2.134 | 0/50 |
| raw | full | replay IB | 4096 | 500 | 7.6 | 1035.9 | 1043.4 | 2.087 | 0/50 |
| raw | full | rebuild IB | 4096 | 1000 | 94.4 | 1775.3 | 1869.9 | 1.870 | 0/50 |
| raw | full | replay IB | 4096 | 1000 | 14.0 | 1787.2 | 1802.0 | 1.802 | 0/50 |
| raw | full | rebuild IB | 4096 | 2000 | 187.8 | 3102.6 | 3290.2 | 1.645 | 0/50 |
| raw | full | replay IB | 4096 | 2000 | 28.0 | 3092.7 | 3120.6 | 1.560 | 0/50 |
