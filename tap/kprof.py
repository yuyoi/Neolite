#!/usr/bin/env python3
"""kprof (Neolite): per-kernel GPU profile from neoplay 'D' lines (replay var 3, a timestamp after every dispatch).
D bus submit idx dt_us pgm dx dy dz tx ty tz ; dt = end of this dispatch - end of the previous (includes its barrier drain)."""
import sys, collections
rows = []
for l in open(sys.argv[1]):
    if l.startswith('D '):
        f = l.split(); rows.append((f[1], int(f[2]), int(f[3]), float(f[4]), f[5], int(f[6]), int(f[7]), int(f[8]), int(f[9]) * int(f[10]) * int(f[11])))
tot = sum(r[3] for r in rows); n = len(rows)
print(f'{n} dispatches, {tot / 1000:.2f} ms GPU over the window, mean {tot / max(n, 1):.2f} us per dispatch')
by = collections.defaultdict(lambda: [0, 0.0, collections.Counter(), set()])
for b, sub, i, dt, pgm, dx, dy, dz, thr in rows:
    e = by[pgm]; e[0] += 1; e[1] += dt; e[2][dx * dy * dz] += 1; e[3].add(thr)
print('\ntop kernels by GPU time (shader address = one pipeline):')
print(f'{"pgm":>10} {"n":>6} {"ms":>8} {"%":>6} {"us/each":>8}  workgroups (most common)  threads/wg')
for pgm, (c, t, wg, thr) in sorted(by.items(), key=lambda x: -x[1][1])[:30]:
    print(f'{pgm:>10} {c:6d} {t / 1000:8.2f} {100 * t / tot:6.1f} {t / c:8.2f}  {", ".join(f"{k}x{v}" for k, v in wg.most_common(3)):24s}  {sorted(thr)}')
print('\nGPU time by workgroups per dispatch (RX 470 = 32 CUs):')
bk = collections.defaultdict(lambda: [0, 0.0])
for r in rows:
    w = r[5] * r[6] * r[7]
    k = '1' if w <= 1 else '2-8' if w <= 8 else '9-31' if w < 32 else '32-127' if w < 128 else '128-1023' if w < 1024 else '1024+'
    bk[k][0] += 1; bk[k][1] += r[3]
for k in ['1', '2-8', '9-31', '32-127', '128-1023', '1024+']:
    if k in bk: print(f'  {k:>9} wg: {bk[k][0]:6d} dispatches, {bk[k][1] / 1000:8.2f} ms ({100 * bk[k][1] / tot:5.1f}%), {bk[k][1] / bk[k][0]:6.2f} us each')
print('\nper card:')
for b in sorted(set(r[0] for r in rows)):
    rr = [r for r in rows if r[0] == b]; t = sum(r[3] for r in rr)
    print(f'  bus {b}: {len(rr)} dispatches, {t / 1000:.2f} ms, {t / len(rr):.2f} us each')
# one token's dispatch sequence on the first card (pgm ids numbered by first appearance)
if '--seq' in sys.argv:
    b0 = rows[0][0]; ids = {}; out = []
    rr = [r for r in rows if r[0] == b0]
    for r in rr[:int(sys.argv[sys.argv.index('--seq') + 1])]:
        k = ids.setdefault(r[4], len(ids))
        out.append(f'k{k}:{r[5] * r[6] * r[7]}wg/{r[8]}t:{r[3]:.1f}')
    print(f'\nbus {b0} dispatch sequence (kernel id:workgroups/threads:us):')
    for i in range(0, len(out), 8): print('  ' + '  '.join(out[i:i + 8]))
