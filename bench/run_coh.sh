#!/bin/sh
# Coherence test on ONE idle RX 470. Usage: PB_PCI_BUS=07 ./run_coh.sh [--vram]
# Writes coh_bus<bus>[_vram].md and prints it. Stops at the first failed smoke.
set -u
: "${PB_PCI_BUS:?set PB_PCI_BUS=<hex bus of an idle RX 470>}"
[ -f /usr/share/vulkan/icd.d/radeon_icd.json ] && export VK_DRIVER_FILES=/usr/share/vulkan/icd.d/radeon_icd.json
tag=""; [ "${1:-}" = "--vram" ] && tag="_vram"
out="coh_bus${PB_PCI_BUS}${tag}.md"
{
  echo "# Neolite coherence test: PCI bus ${PB_PCI_BUS}, $(date -u +%F)"
  echo "kernel $(uname -r); mesa-vulkan-drivers $(dpkg-query -W -f='${Version}' mesa-vulkan-drivers 2>/dev/null)"
  echo
  echo "## smoke"
  ./coh_vk --smoke  || { echo "coh_vk smoke FAILED (exit $?)"; exit 1; }
  ./coh_raw --smoke || { echo "coh_raw smoke FAILED (exit $?) - stop here, send dmesg"; exit 1; }
  echo
  echo "## Vulkan (RADV)"
  ./coh_vk "$@"
  echo
  echo "## raw PM4"
  ./coh_raw "$@"
} 2>&1 | tee "$out"
echo "saved: $out"
