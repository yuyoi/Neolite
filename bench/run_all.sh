#!/bin/sh
# Full dispatch-cost run on ONE idle RX 470. Usage: PB_PCI_BUS=07 ./run_all.sh
# Writes results_bus<bus>.md and prints it.
set -u
: "${PB_PCI_BUS:?set PB_PCI_BUS=<hex bus of an idle RX 470>}"
# Load only the AMD Vulkan driver (a second vendor's ICD in the rig can get in the way). Harmless elsewhere.
[ -f /usr/share/vulkan/icd.d/radeon_icd.json ] && export VK_DRIVER_FILES=/usr/share/vulkan/icd.d/radeon_icd.json
out="results_bus${PB_PCI_BUS}.md"
{
  echo "# Neolite dispatch cost: PCI bus ${PB_PCI_BUS}, $(date -u +%F)"
  echo "kernel $(uname -r); mesa-vulkan-drivers $(dpkg-query -W -f='${Version}' mesa-vulkan-drivers 2>/dev/null)"
  echo
  echo "## smoke"
  ./vk_bench --smoke  || { echo "vk smoke FAILED (exit $?)"; exit 1; }
  ./raw_bench --smoke || { echo "raw smoke FAILED (exit $?) - stop here, send dmesg"; exit 1; }
  echo
  echo "## Vulkan (RADV)"
  ./vk_bench
  echo
  echo "## raw PM4 (libdrm_amdgpu)"
  ./raw_bench
  echo
  echo "## dmesg after (amdgpu lines, last 10)"
  dmesg 2>/dev/null | grep -i amdgpu | tail -10 || echo "(dmesg needs sudo)"
} 2>&1 | tee "$out"
echo "saved: $out"
