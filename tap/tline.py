#!/usr/bin/env python3
"""tline (Neolite): rebuild the GPU timeline of the armed window.
Inputs: tap.bin.<pid> (submit times per card, ip types) + play.out ('S bus seq t_ns gpu_us' per compute submit).
Model: a compute submit starts at max(its CPU submit time, end of the previous one on that card), runs gpu_us.
That ignores kernel submit latency, so idle found here is a LOWER bound on the real idle.
Prints: busy vs idle over the window (union over all 5 cards), and the idle gaps classed by what ends them."""
import struct, sys, glob, collections

tap = sys.argv[1]; play = sys.argv[2]
d = open(tap, 'rb').read(); w = struct.unpack(f'<{len(d) // 4}I', d)
fdbus, subs = {}, []
i = 0
while i < len(w):
    k, n = w[i + 1], w[i + 2]; p = w[i + 3:i + 3 + n]
    if k == 1: fdbus[p[0]] = p[1]
    elif k == 2:
        ips = [p[8 + 5 * j] for j in range((len(p) - 8) // 5)]
        subs.append((p[3] | (p[4] << 32), p[0], p[1], ips, p[7]))
    i += 3 + n
g = {}
for l in open(play):
    if l.startswith('S '):
        _, bus, seq, t, us = l.split(); g[int(seq)] = float(us)
arm = [s for s in subs if s[4]]
T0, T1 = min(s[0] for s in arm), max(s[0] for s in arm)
iv = []   # (start, end, bus, kind)
gfx = []
for bus_fd in set(s[1] for s in arm):
    bus = fdbus.get(bus_fd, 0); prev = 0
    for t, fd, seq, ips, dmp in sorted(s for s in arm if s[1] == bus_fd):
        if 1 in ips and seq in g:
            st = max(t, prev); en = st + g[seq] * 1000; prev = en
            iv.append((st, en, bus, seq, t))
        elif 0 in ips:
            gfx.append((t, bus))
iv.sort()
win0, win1 = iv[0][0], max(e for _, e, *_ in iv)
busy, cur_s, cur_e = 0, None, None
gaps = []
for s, e, bus, seq, t in iv:
    if cur_e is None: cur_s, cur_e = s, e; continue
    if s > cur_e:
        busy += cur_e - cur_s; gaps.append((cur_e, s, bus, t)); cur_s, cur_e = s, e
    else: cur_e = max(cur_e, e)
busy += cur_e - cur_s
span = win1 - win0
print(f'window {span / 1e6:.2f} ms: GPU busy (any card) {busy / 1e6:.2f} ms = {100 * busy / span:.1f}%, idle {(span - busy) / 1e6:.2f} ms')
print(f'compute submits {len(iv)}, gfx-ring (copy/handoff) submits {len(gfx)}')
cls = collections.Counter(); cnt = collections.Counter()
for a, b, bus, t in gaps:
    # what ended the gap: a gfx submit (handoff) shortly before this compute submit?
    h = [x for x in gfx if a - 1e5 <= x[0] <= b]
    k = 'after handoff copy' if h else 'CPU recording/submit'
    cls[k] += b - a; cnt[k] += 1
for k in cls: print(f'  idle {cls[k] / 1e6:7.2f} ms in {cnt[k]:4d} gaps: {k}')
big = sorted(gaps, key=lambda x: x[0] - x[1])[:12]
print('largest gaps (ms at, ms long, next card):')
for a, b, bus, t in big: print(f'  {(a - win0) / 1e6:8.2f}  {(b - a) / 1e6:6.3f}  bus {bus:02x}')
# per-card: gpu time vs span between its first and last submit
per = collections.defaultdict(list)
for s, e, bus, seq, t in iv: per[bus].append((s, e))
for bus, L in sorted(per.items()):
    print(f'bus {bus:02x}: gpu {sum(e - s for s, e in L) / 1e6:6.2f} ms in {len(L)} submits')
