# Neolite dispatch cost: PCI bus 07, 2026-12-21
kernel 6.12.118+deb13-amd64; mesa-vulkan-drivers 25.0.7-2+deb13u1

## smoke
vk device 0: AMD Radeon RX 470 Graphics (RADV POLARIS10) vendor 1002 bus 01
vk device 1: AMD Radeon RX 470 Graphics (RADV POLARIS10) vendor 1002 bus 03
vk device 2: AMD Radeon RX 470 Graphics (RADV POLARIS10) vendor 1002 bus 04
vk device 3: AMD Radeon RX 470 Graphics (RADV POLARIS10) vendor 1002 bus 05
vk device 4: AMD Radeon RX 470 Graphics (RADV POLARIS10) vendor 1002 bus 06
vk device 5: AMD Radeon RX 470 Graphics (RADV POLARIS10) vendor 1002 bus 07
# vk: AMD Radeon RX 470 Graphics (RADV POLARIS10), PCI bus 07, timestampPeriod 40.00 ns
# vk shader: embedded hand-written SPIR-V (532 bytes)
# reps 1 (median), warmup 3, fence timeout 2 s, buffer 64 uints, 1 workgroup x 64 threads per dispatch
| path | queue | sync | N | rec us/disp | submit us | wall us/disp | gpu us/disp | result |
|---|---|---|---|---|---|---|---|---|
SMOKE vk compute: d[0]=1 d[63]=1 (want 1 1) PASS
SMOKE vk graphics: d[0]=1 d[63]=1 (want 1 1) PASS
# raw: 0000:07:00.0 (/dev/dri/renderD134), asic 0x67df, family VI, 32 CUs, drm 3.61, gpu counter 25.0 MHz, shader 36 bytes
SMOKE raw graphics: d[0]=1 d[63]=1 (want 1 1) PASS, wall 134.5 us, gpu 7.52 us
SMOKE raw compute: d[0]=1 d[63]=1 (want 1 1) PASS, wall 109.7 us, gpu 3.04 us

## Vulkan (RADV)
vk device 0: AMD Radeon RX 470 Graphics (RADV POLARIS10) vendor 1002 bus 01
vk device 1: AMD Radeon RX 470 Graphics (RADV POLARIS10) vendor 1002 bus 03
vk device 2: AMD Radeon RX 470 Graphics (RADV POLARIS10) vendor 1002 bus 04
vk device 3: AMD Radeon RX 470 Graphics (RADV POLARIS10) vendor 1002 bus 05
vk device 4: AMD Radeon RX 470 Graphics (RADV POLARIS10) vendor 1002 bus 06
vk device 5: AMD Radeon RX 470 Graphics (RADV POLARIS10) vendor 1002 bus 07
# vk: AMD Radeon RX 470 Graphics (RADV POLARIS10), PCI bus 07, timestampPeriod 40.00 ns
# vk shader: embedded hand-written SPIR-V (532 bytes)
# reps 30 (median), warmup 3, fence timeout 2 s, buffer 64 uints, 1 workgroup x 64 threads per dispatch
| path | queue | sync | N | rec us/disp | submit us | wall us/disp | gpu us/disp | result |
|---|---|---|---|---|---|---|---|---|
| vk | compute | barrier | 1 | 2.548 | 15.3 | 72.282 | 14.72 | OK 30/30 |
| vk | compute | barrier | 100 | 0.320 | 44.5 | 7.176 | 4.79 | OK 30/30 |
| vk | compute | barrier | 1300 | 0.506 | 116.8 | 4.997 | 4.69 | OK 30/30 |
SUMMARY vk   compute  barrier marginal wall 4.945 us/disp, gpu 4.686 us/disp
| vk | compute | none | 1 | 9.107 | 54.9 | 122.163 | 12.00 | OK 30/30 |
| vk | compute | none | 100 | 0.286 | 54.2 | 1.338 | 0.21 | WRONG 30/30 (race, expected) |
| vk | compute | none | 1300 | 0.204 | 62.2 | 0.263 | 0.12 | WRONG 30/30 (race, expected) |
SUMMARY vk   compute  none    marginal wall 0.169 us/disp, gpu 0.115 us/disp
| vk | graphics | barrier | 1 | 8.582 | 52.8 | 111.638 | 5.60 | OK 30/30 |
| vk | graphics | barrier | 100 | 0.630 | 86.4 | 6.691 | 4.50 | OK 30/30 |
| vk | graphics | barrier | 1300 | 0.480 | 115.1 | 4.801 | 4.50 | OK 30/30 |
SUMMARY vk   graphics barrier marginal wall 4.719 us/disp, gpu 4.496 us/disp
| vk | graphics | none | 1 | 8.547 | 52.9 | 143.234 | 5.60 | OK 30/30 |
| vk | graphics | none | 100 | 0.268 | 51.9 | 1.119 | 0.06 | WRONG 30/30 (race, expected) |
| vk | graphics | none | 1300 | 0.190 | 56.3 | 0.181 | 0.06 | WRONG 30/30 (race, expected) |
SUMMARY vk   graphics none    marginal wall 0.071 us/disp, gpu 0.054 us/disp

## raw PM4 (libdrm_amdgpu)
# raw: 0000:07:00.0 (/dev/dri/renderD134), asic 0x67df, family VI, 32 CUs, drm 3.61, gpu counter 25.0 MHz, shader 36 bytes
# reps 30 (median), warmup 3, fence timeout 2 s, buffer 64 uints, 1 workgroup x 64 threads per dispatch
| path | queue | sync | N | rec us/disp | submit us | wall us/disp | gpu us/disp | result |
|---|---|---|---|---|---|---|---|---|
| raw | compute | full | 1 | 0.403 | 13.1 | 49.458 | 1.28 | OK 30/30 |
| raw | compute | full | 100 | 0.045 | 14.0 | 1.652 | 1.12 | OK 30/30 |
| raw | compute | full | 1300 | 0.083 | 56.0 | 1.327 | 1.11 | OK 30/30 |
SUMMARY raw  compute  full    marginal wall 1.290 us/disp, gpu 1.111 us/disp
| raw | compute | pf | 1 | 0.888 | 27.5 | 77.503 | 1.28 | OK 30/30 |
| raw | compute | pf | 100 | 0.059 | 28.2 | 1.460 | 0.60 | WRONG 30/30 (stale L1, possible) |
| raw | compute | pf | 1300 | 0.050 | 54.6 | 0.720 | 0.56 | WRONG 30/30 (stale L1, possible) |
SUMMARY raw  compute  pf      marginal wall 0.661 us/disp, gpu 0.558 us/disp
| raw | compute | none | 1 | 0.866 | 27.5 | 78.032 | 1.28 | OK 30/30 |
| raw | compute | none | 100 | 0.049 | 27.4 | 0.923 | 0.15 | WRONG 30/30 (race, expected) |
| raw | compute | none | 1300 | 0.041 | 31.5 | 0.239 | 0.14 | WRONG 30/30 (race, expected) |
SUMMARY raw  compute  none    marginal wall 0.179 us/disp, gpu 0.143 us/disp
| raw | graphics | full | 1 | 0.722 | 26.1 | 74.106 | 4.16 | OK 30/30 |
| raw | graphics | full | 100 | 0.082 | 27.4 | 1.934 | 1.09 | OK 30/30 |
| raw | graphics | full | 1300 | 0.036 | 33.8 | 1.252 | 1.05 | OK 30/30 |
SUMMARY raw  graphics full    marginal wall 1.196 us/disp, gpu 1.044 us/disp
| raw | graphics | pf | 1 | 0.822 | 27.2 | 75.363 | 4.16 | OK 30/30 |
| raw | graphics | pf | 100 | 0.057 | 27.2 | 1.381 | 0.63 | WRONG 30/30 (stale L1, possible) |
| raw | graphics | pf | 1300 | 0.050 | 48.3 | 0.667 | 0.52 | WRONG 30/30 (stale L1, possible) |
SUMMARY raw  graphics pf      marginal wall 0.610 us/disp, gpu 0.514 us/disp
| raw | graphics | none | 1 | 0.762 | 27.5 | 75.541 | 4.16 | OK 30/30 |
| raw | graphics | none | 100 | 0.049 | 27.2 | 0.865 | 0.12 | WRONG 30/30 (race, expected) |
| raw | graphics | none | 1300 | 0.041 | 31.8 | 0.224 | 0.13 | WRONG 30/30 (race, expected) |
SUMMARY raw  graphics none    marginal wall 0.166 us/disp, gpu 0.126 us/disp

## dmesg after (amdgpu lines, last 10)
