#!/usr/bin/env python3
"""isa2bin: turn the 'Assembly' internal representation that RADV/ACO prints
(VK_KHR_pipeline_executable_properties, dumped by vk_isa) into the raw code bytes
the GPU runs: every instruction line carries its encoding after ';', then the
'constant data' block (PC-relative tables, e.g. the IQ4_XS kvalues) follows the code.

usage: isa2bin.py iq4_isa.txt out.bin
Prints code size, constant-data offset and the s_getpc targets so the layout can be checked.
"""
import re, struct, sys

src, out = sys.argv[1], sys.argv[2]
lines = open(src).read().split('\n')
start = next(i for i, l in enumerate(lines) if l.startswith('===== IR Assembly'))
words, const, in_const = [], [], False
getpc = []  # (byte offset after s_getpc, register)
pending_pc = None
for l in lines[start + 1:]:
    if l.startswith('===== IR'):
        break
    if '/* constant data */' in l:
        in_const = True
        continue
    if in_const:
        m = re.match(r'\s*\[(\d+)\]\s+(.*)', l)
        if m:
            off = int(m.group(1))
            ws = [int(w, 16) for w in m.group(2).split()]
            assert off == len(const) * 4, (off, len(const))
            const += ws
        continue
    if ';' not in l:
        continue
    asm, enc = l.split(';', 1)
    ws = [int(w, 16) for w in enc.split()]
    if not ws:
        continue
    if 's_getpc_b64' in asm:
        words += ws
        pending_pc = (len(words) * 4, asm.strip())
        continue
    if pending_pc and 's_add_u32' in asm and '0x' in asm:
        lit = int(asm.split(',')[-1].strip(), 16)
        getpc.append((pending_pc[0], lit, pending_pc[0] + lit))
        pending_pc = None
    words += ws

code = len(words) * 4
print(f'code {code} bytes, constant data {len(const) * 4} bytes')
for pc, lit, tgt in getpc:
    print(f's_getpc after {pc:#x} + {lit:#x} -> {tgt:#x}')
# ACO puts constant data right after the code (aligned); pad to the first target if there is one.
cstart = getpc[0][2] if getpc else code
assert cstart >= code, (cstart, code)
pad = (cstart - code) // 4
blob = words + [0xBF800000] * pad + const  # s_nop as filler
# instruction prefetch runs past the end: add 64 s_endpgm-safe zero... use s_code_end-like s_nop padding
blob += [0xBF800000] * 64
open(out, 'wb').write(struct.pack(f'<{len(blob)}I', *blob))
print(f'wrote {out}: {len(blob) * 4} bytes (constant data at {cstart:#x})')
