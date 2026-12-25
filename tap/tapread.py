#!/usr/bin/env python3
"""tapread: decode a neotap capture (Neolite). Usage: tapread.py tap.bin.<pid> [--dump N]
Prints: fd -> PCI bus, submit timeline per fd (ip, ib sizes, gaps), and for the armed (dumped)
submits a PM4 census: dispatches, barriers, cache ops, CP DMA, register writes per dispatch."""
import struct, sys, collections

OPS = {0x10: 'NOP', 0x15: 'DISPATCH_DIRECT', 0x16: 'DISPATCH_INDIRECT', 0x3C: 'WAIT_REG_MEM', 0x37: 'WRITE_DATA',
       0x40: 'COPY_DATA', 0x43: 'SURFACE_SYNC', 0x46: 'EVENT_WRITE', 0x47: 'EVENT_WRITE_EOP', 0x49: 'RELEASE_MEM',
       0x50: 'DMA_DATA', 0x58: 'ACQUIRE_MEM', 0x76: 'SET_SH_REG', 0x69: 'SET_CONTEXT_REG', 0x79: 'SET_UCONFIG_REG',
       0x3F: 'INDIRECT_BUFFER', 0x33: 'INDIRECT_BUFFER_CONST', 0x28: 'CONTEXT_CONTROL', 0x11: 'SET_BASE',
       0x12: 'CLEAR_STATE', 0x2D: 'DRAW_INDEX_AUTO', 0x4A: 'PREAMBLE_CNTL', 0x80: 'LOAD_SH_REG', 0x34: 'PFP_SYNC_ME',
       0x27: 'INDEX_TYPE', 0x23: 'NUM_INSTANCES', 0x2F: 'EVENT_WRITE?', 0x22: 'COND_EXEC', 0x41: 'CP_DMA'}
EV = {0x07: 'CS_PARTIAL_FLUSH', 0x04: 'CACHE_FLUSH_TS?', 0x28: 'BOTTOM_OF_PIPE_TS', 0x14: 'CACHE_FLUSH_AND_INV_TS',
      0x16: 'CS_DONE', 0x0f: 'VS_PARTIAL_FLUSH', 0x10: 'PS_PARTIAL_FLUSH', 0x2f: 'THREAD_TRACE?'}
SH = {0xB810: 'START_X', 0xB81C: 'NUM_THREAD_X', 0xB830: 'PGM_LO', 0xB848: 'PGM_RSRC1', 0xB84C: 'PGM_RSRC2',
      0xB854: 'RESOURCE_LIMITS', 0xB858: 'STATIC_TM_SE0', 0xB860: 'TMPRING_SIZE', 0xB864: 'STATIC_TM_SE2', 0xB900: 'USER_DATA_0'}


def read(path):
    d = open(path, 'rb').read()
    w = struct.unpack(f'<{len(d) // 4}I', d[:len(d) // 4 * 4])
    i, recs = 0, []
    while i + 3 <= len(w):
        assert w[i] == 0x5041544E, (i, hex(w[i]))
        kind, n = w[i + 1], w[i + 2]
        recs.append((kind, w[i + 3:i + 3 + n]))
        i += 3 + n
    return recs


def walk(dw):
    i = 0
    while i < len(dw):
        h = dw[i]; t = h >> 30
        if t == 3:
            cnt, op = (h >> 16) & 0x3fff, (h >> 8) & 0xff
            yield op, dw[i + 1:i + 2 + cnt]
            i += cnt + 2
        elif t == 2:
            i += 1
        else:
            i += ((h >> 16) & 0x3fff) + 2 if t == 0 else 1


def main():
    recs = read(sys.argv[1])
    fdbus = {}
    subs = collections.defaultdict(list)
    ibs = collections.defaultdict(list)   # (fd, seq) -> [(va, dwords)]
    for kind, p in recs:
        if kind == 1: fdbus[p[0]] = p[1]
        elif kind == 2:
            fd, seq, t = p[0], p[1], p[3] | (p[4] << 32)
            ibl = [tuple(p[8 + 5 * k:13 + 5 * k]) for k in range((len(p) - 8) // 5)]
            subs[fd].append((seq, t, p[7], ibl))
        elif kind == 3:
            ibs[(p[0], p[1])].append((p[2] | (p[3] << 32), p[5:5 + p[4]]))
    print('fds:', {fd: f'{b:02x}' for fd, b in fdbus.items()})
    for fd, L in subs.items():
        ips = collections.Counter(ib[0] for s in L for ib in s[3])
        dumped = [s for s in L if s[2]]
        print(f'fd {fd} bus {fdbus.get(fd, 0):02x}: {len(L)} submits, ip types {dict(ips)}, dumped {len(dumped)}')
    # armed window: per-fd submit gaps and PM4 census
    tot = collections.Counter(); per_fd = {}
    all_dumped = sorted((s[1], fd, s) for fd, L in subs.items() for s in L if s[2])
    if not all_dumped:
        print('no armed submits'); return
    t0 = all_dumped[0][0]
    print('\narmed window submits (t ms rel, fd/bus, ip, IB dw):')
    for t, fd, s in all_dumped[:400]:
        print(f'  {(t - t0) / 1e6:8.3f}  bus {fdbus.get(fd, 0):02x}  seq {s[0]}  ' +
              ' '.join(f'ip{ib[0]}:{ib[4]}dw' for ib in s[3]))
    for t, fd, s in all_dumped:
        c = per_fd.setdefault(fd, collections.Counter())
        regs_per_disp, cur = [], 0
        for va, dw in ibs[(fd, s[0])]:
            for op, body in walk(dw):
                name = OPS.get(op, f'op{op:02x}')
                c[name] += 1; tot[name] += 1
                if op == 0x46 and body:
                    c['ev:' + EV.get(body[0] & 0x3f, hex(body[0] & 0x3f))] += 1
                if op == 0x76 and body:
                    reg = 0xB000 + body[0] * 4
                    c['sh:' + SH.get(reg, hex(reg))] += 1
                    cur += len(body) - 1
                if op == 0x15:
                    regs_per_disp.append(cur); cur = 0
        if regs_per_disp:
            c['_sh_dw_per_dispatch_x100'] += int(100 * sum(regs_per_disp) / len(regs_per_disp))
    for fd, c in per_fd.items():
        print(f'\nbus {fdbus.get(fd, 0):02x} PM4 census over armed submits:')
        for k, v in sorted(c.items(), key=lambda x: -x[1]):
            print(f'  {v:7d}  {k}')
    if '--dump' in sys.argv:
        n = int(sys.argv[sys.argv.index('--dump') + 1])
        t, fd, s = all_dumped[0]
        k = 0
        for va, dw in ibs[(fd, s[0])]:
            print(f'\n-- IB va {va:#x} {len(dw)} dw (bus {fdbus.get(fd, 0):02x} seq {s[0]})')
            for op, body in walk(dw):
                name = OPS.get(op, f'op{op:02x}')
                extra = ''
                if op == 0x76: extra = SH.get(0xB000 + body[0] * 4, hex(0xB000 + body[0] * 4))
                if op == 0x46: extra = EV.get(body[0] & 0x3f, hex(body[0] & 0x3f))
                print(f'  {name:18s} {extra:16s} ' + ' '.join(f'{x:08x}' for x in body[:12]))
                k += 1
                if k >= n: return


main()
