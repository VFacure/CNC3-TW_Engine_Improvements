"""Lists inclusive return addresses of a profile report whose preceding call targets a VA range.
Usage: callsite.py REPORT LO HI [--min PCT]   (LO/HI hex). Shows return_va, pct, call insn, caller func."""
import argparse, re, _deps
from pe import Image
ap = argparse.ArgumentParser(); ap.add_argument('report'); ap.add_argument('lo'); ap.add_argument('hi'); ap.add_argument('--min', type=float, default=0.3)
a = ap.parse_args(); lo, hi = int(a.lo, 16), int(a.hi, 16)
im = Image(); txt = open(a.report, errors='replace').read()
sec = txt.split('[inclusive]')[1].split('\n[')[0].splitlines()[1:]
for l in sec:
    p = l.split()
    if len(p) < 3 or p[0].startswith('#'): continue
    ra, pct = int(p[0], 16), float(p[2])
    if pct < a.min or not (im.text_lo <= ra < im.text_hi): continue
    for back in (5, 6, 2, 3, 7):
        ins = next(im.md.disasm(im.read(ra - back, 16), ra - back, 1), None)
        if ins and ins.mnemonic == 'call' and ins.address + ins.size == ra: break
    else: continue
    tgt = None
    if ins.op_str.startswith('0x'): tgt = int(ins.op_str, 16)
    if tgt is not None and lo <= tgt < hi or (lo == 0 and tgt is None):
        print(f'{ra:08x} {pct:6.2f}%  {ins.mnemonic} {ins.op_str:28s} in ~{im.func_start(ra) or 0:08x}')
