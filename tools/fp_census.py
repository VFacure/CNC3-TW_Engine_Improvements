"""Counts x87 vs SSE floating-point instructions in the engine .text (linear sweep; approximate)."""
import collections, _deps, capstone
from pe import Image
im = Image(); md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32); md.skipdata = True
c = collections.Counter(); ranges = collections.Counter()
for ins in md.disasm_lite(im.text(), im.text_lo):
    a, sz, m, ops = ins
    if m.startswith('f') and m not in ('femms',):
        c['x87'] += 1; ranges[('x87', a >> 20)] += 1
        if m in ('fldcw', 'fnstcw', 'fstcw'): c[m] += 1
    elif m.endswith(('ss', 'sd', 'ps', 'pd')) and not m.startswith(('movs', 'cmps', 'lods', 'stos', 'scas')) or m.startswith(('cvt', 'ucomis', 'comis')):
        c['sse'] += 1; ranges[('sse', a >> 20)] += 1
        if m.endswith('sd') or m.endswith('pd'): c['sse_double'] += 1
    elif m in ('ldmxcsr', 'stmxcsr'): c[m] += 1
print(dict(c))
for k in sorted(set(r for _, r in ranges)): print(f'{k:#x}xxxxx  x87={ranges[("x87", k)]}  sse={ranges[("sse", k)]}')
