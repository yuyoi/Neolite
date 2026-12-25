"""Sanity-check a hand-written SPIR-V header: word counts chain exactly to the end,
ids < bound, every used id is defined. Not a full validator (spirv-val is).
Run: python3 check_spv.py [bump_spv.h | coh_spv.h]"""
import re, sys, pathlib

name = sys.argv[1] if len(sys.argv) > 1 else "bump_spv.h"
src = pathlib.Path(__file__).with_name(name).read_text()
body = src[src.index("{", src.index("_spv[]")) + 1: src.rindex("};")]
body = re.sub(r"/\*.*?\*/", "", body, flags=re.S)
words = []
for m in re.finditer(r"SPV_OP\(\s*(\d+)\s*,\s*(\d+)\s*\)|(0x[0-9A-Fa-f]+|\d+)", body):
    words.append((int(m[1]) << 16) | int(m[2]) if m[1] else int(m[3], 0))

assert words[0] == 0x07230203, "magic"
bound = words[3]
i, n_ops = 5, 0
RESULT_AT = {19: 0, 33: 0, 21: 0, 23: 0, 32: 0, 29: 0, 30: 0, 248: 0,
             59: 1, 43: 1, 54: 1, 65: 1, 61: 1, 128: 1, 68: 1, 130: 1}
seen = set()
while i < len(words):
    wc, op = words[i] >> 16, words[i] & 0xFFFF
    assert wc >= 1 and i + wc <= len(words), f"bad word count at word {i}"
    if op in RESULT_AT:
        rid = words[i + 1 + RESULT_AT[op]]
        assert 0 < rid < bound, f"id {rid} >= bound {bound}"
        assert rid not in seen, f"id {rid} defined twice"
        seen.add(rid)
    i += wc
    n_ops += 1
assert i == len(words)
# second pass: id operands of the instructions we use must be defined somewhere
ID_OPERANDS = {65: None, 61: [3], 128: [3, 4], 130: [3, 4], 68: [3], 62: [1, 2], 59: [1], 43: [1], 32: [3],
               29: [2], 30: None, 23: [2], 33: None, 54: [1, 4]}
i = 5
while i < len(words):
    wc, op = words[i] >> 16, words[i] & 0xFFFF
    if op in ID_OPERANDS:
        idx = ID_OPERANDS[op]
        if idx is None:
            idx = [k for k in range(1, wc) if not (op in RESULT_AT and k == 1 + RESULT_AT[op])]
            if op == 65:
                idx = [1] + list(range(3, wc))
        for k in idx:
            assert words[i + k] in seen, f"op {op} at word {i}: id {words[i + k]} is never defined"
    i += wc
print(f"{name} OK: {len(words)} words, {n_ops} instructions, {len(seen)} result ids, bound {bound}")
