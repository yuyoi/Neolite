# Neolite: raw PM4 compute on AMD RX 470 / RX 580 (Polaris), no Vulkan in between

*RX 470 / RX470 · RX 480 / RX480 · RX 570 / RX570 · RX 580 / RX580 · AMD Polaris (gfx803, GCN 4, GFX8) · amdgpu · libdrm · Mesa RADV · llama.cpp · local LLM*

**Neolite** talks to a Polaris card directly: it builds the PM4 command packets itself and hands them to the normal Linux `amdgpu` kernel driver through libdrm. We built it to find out where the time goes when an old mining card runs a language model, and it paid off in two places:

1. **A preload library that makes RADV compute faster.** RADV sends a shader prefetch before every dispatch. For the many tiny dispatches of an LLM that is pure waste. `tap/neotap.c` removes them at submit time: **+13 %** on a 35B MoE model, output bit-identical.
2. **The reason small dispatches are slow on these cards.** On GFX8, RADV's normal storage barrier also flushes the L2 cache. That makes a tiny dispatch cost about 5 µs instead of 1.3.

> **Status: research code that works on real hardware.** Tested on Sapphire RX 470 8 GB mining cards only (Debian 13, kernel 6.12.118, Mesa 25.0.7). It is not a driver you install, and it does not run a whole model by itself. Its sister project [Rosetta-Valight](https://github.com/yuyoi/Rosetta-Valight) is the one to use for a faster llama.cpp.

## The tap: +13 % without touching Mesa or llama.cpp

```bash
sudo apt install build-essential libdrm-dev
cd tap
gcc -O2 -shared -fPIC -o libneotap.so neotap.c -I/usr/include/libdrm -ldl -lpthread

NEOTAP_NOPF=1 NEOTAP_OUT=/tmp/tap LD_PRELOAD=$PWD/libneotap.so \
  llama-server -m model.gguf -ngl 99
```

When the program exits it prints how many prefetches it removed.

| Qwen 35B-A3B MoE, IQ4_XS, five RX 470s, llama-server, 128 tokens after 512, greedy | Without | With the tap | Change |
|---|---|---|---|
| Clocks on auto | 23.42 t/s | **26.57 t/s** | +13.4 % |
| Clocks held high | 23.68 t/s | **26.75 t/s** | +13.0 % |

Both columns already used a light barrier (see below) in a patched llama.cpp. With stock barriers the gain should be smaller. We did not measure that.

- `NEOTAP_OUT` is required: the library does nothing without it. It writes a small record per submit to `<path>.<pid>`, so the file keeps growing: 37 MB in 15 hours on a lightly used server here. Restart the program and delete the old file now and then.
- It needs a CPU with SSE4.1, and it only touches the compute queue. Leave `GGML_VK_ALLOW_GRAPHICS_QUEUE` unset, or nothing is removed.
- It only removes packets that copy a shader onto itself (source = destination, the prefetch form). Real copies stay.
- For GFX8 with RADV only. The packet layout of newer cards is different: don't use it there.

The same library records what RADV sends. `NEOTAP_ARM=<file>` dumps the full command buffers while that file exists, and `tap/tapread.py` decodes them (dispatches, barriers, cache operations, registers per dispatch).

### The two-rows version (experimental)

`tap/neotap_rows2.c` is the same library plus two parts for the *two rows* mode of [Rosetta-Valight's llama.cpp b13494 patch](https://github.com/yuyoi/Rosetta-Valight/tree/main/llama_b13494), where a second token is already on the cards while the first is being finished:

- `NEOTAP_SHADOW=1` moves RADV's command buffers into ordinary memory and pushes the used part to the card at submit. The library can then read and patch them without slow uncached reads.
- `neotap_nosync(1)`, called by the patched llama.cpp, leaves buffers shared between cards out of the kernel's buffer list. Otherwise the kernel makes one card wait for all queued work of the other. The program must then order the cards itself, as the patch does with semaphores. **Don't call it from a program that doesn't.**

```bash
gcc -O2 -msse4.1 -shared -fPIC -o libneotap_rows2.so neotap_rows2.c -I/usr/include/libdrm -ldl -lpthread
```

For everything else use the plain `neotap.c`.

**Careful with `NEOTAP_PLAY`.** It replays captured work on the card with a timestamp after every dispatch, which gives a true per-kernel profile (`kprof.py`, `tline.py`). It writes over the live model's memory and can hang the card. Use it for profiling on a machine you can reset, and stop the program afterwards. Never use it on a server people talk to.

## What a dispatch costs

One RX 470, the same tiny kernel (one 64-thread workgroup) 1,300 times in one submission, median of 30 runs, cost per extra dispatch:

| Path | Compute queue | Graphics queue | Correct? |
|---|---|---|---|
| Vulkan (RADV), normal barrier | 4.95 µs | 4.72 µs | yes |
| Vulkan (RADV), light barrier | 1.45 µs | 1.45 µs | yes |
| **Raw PM4, full sync** | **1.29 µs** | **1.20 µs** | yes |
| Raw PM4, wait only, no cache invalidate | 0.66 µs | 0.61 µs | no, stale L1 |
| No sync at all, either path | 0.07 to 0.19 µs | | no, race |

So the whole gap was the barrier, not Vulkan itself. On GFX8, RADV adds an L2 writeback and invalidate to every storage-write to storage-read barrier. Between two compute shaders the L2 is shared, so waiting plus an L1 and scalar-cache invalidate is enough.

**The light barrier** is a normal `vkCmdPipelineBarrier` with source access `0` and destination access `VK_ACCESS_UNIFORM_READ_BIT`, compute stage to compute stage. RADV turns that into exactly the wait plus L1 and scalar-cache invalidate. **It is not what the Vulkan spec asks for after a storage write.** It is a trick for RADV on GFX8, it belongs behind a switch, and you still need the full barrier before and after copies, fills and readbacks (small ones bypass the L2).

### Is it safe?

`coh_vk` and `coh_raw` try to break it: two buffers ping-pong for 64 steps, and every workgroup reads what a far-away workgroup just wrote. The raw version can also force each step onto the half of the card that did not write its input.

- **0 wrong elements** for the light barrier and for raw full sync, at 7 sizes from 8 KB to 8 MB, in system RAM and in VRAM, on both queues.
- The same test does catch the unsafe modes: no sync failed at every size, and leaving out the L1 invalidate failed at every size up to 64 KB.

That is strong evidence for shader-to-shader data on this one card type. It is not a proof.

## Raw submission itself: no gain, and why that is good news

The plan was to record a token's command buffer once and replay it without Vulkan. 500 dependent dispatches, buffers in VRAM, time per fake token:

| Path | µs per token |
|---|---|
| Vulkan, normal barrier, recorded each time | 2,324 |
| Vulkan, light barrier, recorded each time | 1,122 |
| Vulkan, light barrier, recorded once | 1,017 |
| Raw PM4, rebuilt each time | 1,038 |
| Raw PM4, replayed | 1,022 |

With the light barrier, RADV is already at the floor. A full raw driver would save only the recording time, and that mostly overlaps with GPU work. So the fix belongs inside a normal Vulkan program, and we stopped there with the raw path.

One real model kernel does run through it: `kernel/iq4_raw.c` runs an IQ4_XS matrix-vector product with no Vulkan involved, and matches a CPU reference to 1.6e-7.

## What's in here

| Folder | What |
|---|---|
| `tap/` | `neotap.c`, the preload library, and three Python scripts that read its files |
| `bench/` | dispatch cost, cache coherence and replay, each as Vulkan and as raw PM4 |
| `kernel/` | a real LLM kernel through raw PM4, and the tools that get its machine code out of RADV (`vk_isa`, `isa2bin.py`) |
| `docs/RADV_COMPUTE_SGPRS.md` | how RADV lays out registers, descriptors and push constants for compute on GFX8, with source lines |
| `results/` | the raw output behind the tables |

## Run the benches

```bash
sudo apt install build-essential pkg-config libdrm-dev libvulkan-dev clang llvm   # glslc is optional
cd bench && make
./raw_bench --dump                        # prints the packets, opens no device
lspci -d 1002: | grep VGA                 # find an idle card and note its bus
PB_PCI_BUS=07 ./run_all.sh                # dispatch cost
PB_PCI_BUS=07 ./run_coh.sh --vram         # coherence
PB_PCI_BUS=07 ./run_replay.sh --vram      # replay
```

`PB_PCI_BUS` is required, so the tools never pick a card for you. Every submit has a timeout and there is a two-minute watchdog.

**A bad packet can hang the card.** The kernel then resets it, and Polaris cards don't always survive several resets without a power cycle. We saw no resets with these benches on our card. Use a card and a machine you can afford to restart, and stop if a smoke test fails.

The kernel test:

```bash
cd kernel
gcc -O2 -o iq4_raw iq4_raw.c $(pkg-config --cflags --libs libdrm_amdgpu) -lm
PB_PCI_BUS=07 ./iq4_raw iq4xs_w8.bin 8192 2048 --n 1000
```

`iq4xs_w8.bin` is the machine code of `iq4xs_matvec.comp` as RADV compiled it for gfx803 (`glslc -O --target-env=vulkan1.2 -DLLAMA_BINDINGS`).

## Limits

- One card model (RX 470, PCI ID 1002:67df), one Mesa version. Other Polaris cards share the chip family and should behave the same, untested. The packet edits depend on what RADV emits, so check again after a Mesa update.
- Linux only.
- The benches use tiny kernels on purpose. Real model kernels spend more time computing and gain less per dispatch.

## Credits and license

By yuyoi, built with Claude. MIT, see [LICENSE](LICENSE). Packet formats and register values follow Mesa and the Linux `amdgpu` driver, see [THIRD_PARTY.md](THIRD_PARTY.md).
