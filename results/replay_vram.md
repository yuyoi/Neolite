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
SMOKE coh raw graphics all: A[0]=2 A[4095]=4097 (want 2 4097), 0 wrong -> PASS, wall 264.0 us
SMOKE coh raw graphics split: A[0]=2 A[4095]=4097 (want 2 4097), 0 wrong -> PASS, wall 231.8 us
SMOKE coh raw compute all: A[0]=2 A[4095]=4097 (want 2 4097), 0 wrong -> PASS, wall 212.5 us
SMOKE coh raw compute split: A[0]=2 A[4095]=4097 (want 2 4097), 0 wrong -> PASS, wall 374.9 us

## Vulkan (RADV)
# vk: AMD Radeon RX 470 Graphics (RADV POLARIS10), PCI bus 07, maxComputeWorkGroupCount.x 4294967295
# vk buffers: memory type 3, VRAM (CPU-visible), heap 256 MB
# vk shader: coh.spv (896 bytes)
# replay on vk compute queue: 50 tokens (+1 warmup) per row, median per token, fence timeout 5 s
| path | sync | per token | n uints | dispatches/token | CPU prep us | submit+GPU us | total us/token | us/dispatch | bad tokens |
|---|---|---|---|---|---|---|---|---|---|
| vk | barrier | record each | 4096 | 100 | 35.0 | 723.1 | 757.2 | 7.572 | 0/50 |
| vk | barrier | prerecorded | 4096 | 100 | 0.0 | 724.6 | 724.6 | 7.246 | 0/50 |
| vk | light | record each | 4096 | 100 | 35.0 | 589.3 | 624.0 | 6.240 | 0/50 |
| vk | light | prerecorded | 4096 | 100 | 0.0 | 586.1 | 586.1 | 5.861 | 0/50 |
| vk | barrier | record each | 4096 | 500 | 117.0 | 2207.7 | 2323.7 | 4.647 | 0/50 |
| vk | barrier | prerecorded | 4096 | 500 | 0.0 | 2216.8 | 2216.8 | 4.434 | 0/50 |
| vk | light | record each | 4096 | 500 | 115.2 | 1005.7 | 1121.8 | 2.244 | 0/50 |
| vk | light | prerecorded | 4096 | 500 | 0.0 | 1016.2 | 1016.5 | 2.033 | 0/50 |
| vk | barrier | record each | 4096 | 1000 | 212.7 | 4046.8 | 4259.4 | 4.259 | 0/50 |
| vk | barrier | prerecorded | 4096 | 1000 | 0.0 | 4052.8 | 4052.8 | 4.053 | 0/50 |
| vk | light | record each | 4096 | 1000 | 210.1 | 1664.1 | 1871.0 | 1.871 | 0/50 |
| vk | light | prerecorded | 4096 | 1000 | 0.0 | 1687.5 | 1687.6 | 1.688 | 0/50 |
| vk | barrier | record each | 4096 | 2000 | 403.8 | 7704.7 | 8107.8 | 4.054 | 0/50 |
| vk | barrier | prerecorded | 4096 | 2000 | 0.0 | 7665.3 | 7665.4 | 3.833 | 0/50 |
| vk | light | record each | 4096 | 2000 | 400.7 | 3018.8 | 3418.4 | 1.709 | 0/50 |
| vk | light | prerecorded | 4096 | 2000 | 0.0 | 3032.3 | 3032.3 | 1.516 | 0/50 |

## raw PM4
# raw: 0000:07:00.0 (/dev/dri/renderD134), asic 0x67df, family VI, 32 CUs, drm 3.61, shader 52 bytes
# CU sets: active 000001fe 000001fe 000001fe 000001fe
#          P      000000aa 000000aa 000000aa 000000aa
#          Q      00000154 00000154 00000154 00000154   split modes ON
# raw buffers: VRAM (CPU-visible)
# replay on raw compute ring: 50 tokens (+1 warmup) per row, median per token, fence timeout 5 s
| path | sync | per token | n uints | dispatches/token | CPU prep us | submit+GPU us | total us/token | us/dispatch | bad tokens |
|---|---|---|---|---|---|---|---|---|---|
| raw | full | rebuild IB | 4096 | 100 | 6.5 | 368.9 | 374.8 | 3.748 | 0/50 |
| raw | full | replay IB | 4096 | 100 | 5.0 | 547.0 | 551.9 | 5.519 | 0/50 |
| raw | full | rebuild IB | 4096 | 500 | 17.3 | 1021.4 | 1038.2 | 2.076 | 0/50 |
| raw | full | replay IB | 4096 | 500 | 8.0 | 1014.6 | 1022.4 | 2.045 | 0/50 |
| raw | full | rebuild IB | 4096 | 1000 | 30.7 | 1667.5 | 1698.8 | 1.699 | 0/50 |
| raw | full | replay IB | 4096 | 1000 | 11.2 | 1695.9 | 1706.5 | 1.706 | 0/50 |
| raw | full | rebuild IB | 4096 | 2000 | 57.6 | 2961.7 | 3019.2 | 1.510 | 0/50 |
| raw | full | replay IB | 4096 | 2000 | 16.7 | 2945.8 | 2962.2 | 1.481 | 0/50 |
