#!/bin/sh
# Neolite replay test on ONE idle RX 470. Usage: PB_PCI_BUS=07 ./run_replay.sh [--vram]
# Per-token cost of k = 100..2000 dependent dispatches: RADV (record each / prerecorded, barrier / light)
# vs raw PM4 (rebuild IB / replay IB). Writes replay_bus<bus>[_vram].md. Smokes first.
set -u
: "${PB_PCI_BUS:?set PB_PCI_BUS=<hex bus of an idle RX 470>}"
[ -f /usr/share/vulkan/icd.d/radeon_icd.json ] && export VK_DRIVER_FILES=/usr/share/vulkan/icd.d/radeon_icd.json
tag=""; [ "${1:-}" = "--vram" ] && tag="_vram"
out="replay_bus${PB_PCI_BUS}${tag}.md"
{
  echo "# Neolite replay test: PCI bus ${PB_PCI_BUS}, $(date -u +%F)"
  echo "kernel $(uname -r); mesa-vulkan-drivers $(dpkg-query -W -f='${Version}' mesa-vulkan-drivers 2>/dev/null)"
  echo
  echo "## smoke"
  ./coh_vk --smoke  || { echo "coh_vk smoke FAILED (exit $?)"; exit 1; }
  ./coh_raw --smoke || { echo "coh_raw smoke FAILED (exit $?) - stop here, send dmesg"; exit 1; }
  echo
  echo "## Vulkan (RADV)"
  ./coh_vk --replay "$@"
  echo
  echo "## raw PM4"
  ./coh_raw --replay "$@"
} 2>&1 | tee "$out"
echo "saved: $out"
