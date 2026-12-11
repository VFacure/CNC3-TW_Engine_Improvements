"""Recovers MSVC RTTI: class name -> vtable VA(s) and method lists. Writes build/rtti.json.
Usage: rtti.py [ClassName ...]   (prints vtables and their first slots for the named classes)"""
import json, re, struct, sys, _deps
from pathlib import Path
from pe import Image
im = Image(); mem = im.mem; base = im.base
rd = [s for s in im.pe.sections if s.Name.startswith(b'.rdata')][0]
rlo, rhi = base + rd.VirtualAddress, base + rd.VirtualAddress + rd.Misc_VirtualSize
def u32(o): return struct.unpack_from('<I', mem, o)[0]
types = {}  # TypeDescriptor VA -> name
for m in re.finditer(rb'\.\?A[VU]([A-Za-z0-9_@?$<>]+?)@@\0', mem):
    td = base + m.start() - 8
    types[td] = m.group(1).decode('latin1')
cols = {}
# COL: sig(0) offset cdOffset pTypeDescriptor pClassHierarchy (x86: absolute pointers)
for o in range(rd.VirtualAddress, rd.VirtualAddress + rd.Misc_VirtualSize - 20, 4):
    if u32(o) == 0 and u32(o + 12) in types and rlo <= u32(o + 16) < rhi:
        cols[base + o] = (types[u32(o + 12)], u32(o + 4))
out = {}
for o in range(rd.VirtualAddress, rd.VirtualAddress + rd.Misc_VirtualSize - 4, 4):
    c = u32(o)
    if c in cols:
        vt = base + o + 4; name, off = cols[c]; n = 0; slots = []
        while True:
            f = u32(vt - base + 4 * n)
            if not (im.text_lo <= f < im.text_hi): break
            if n and (vt + 4 * n) in [base + x for x in ()]: break
            slots.append(f); n += 1
            if u32(vt - base + 4 * n) in cols: break
        out.setdefault(name, []).append({'vtable': vt, 'offset': off, 'slots': slots})
Path('build').mkdir(exist_ok=True)
json.dump(out, open('build/rtti.json', 'w'))
print(len(types), 'type descriptors,', len(cols), 'COLs,', sum(len(v) for v in out.values()), 'vtables')
for want in sys.argv[1:]:
    for v in out.get(want, []):
        print(f"{want} vtable {v['vtable']:08x} (this+{v['offset']}) {len(v['slots'])} slots")
        for i, s in enumerate(v['slots'][:40]): print(f'   [{i:2}] +0x{4*i:03x} {s:08x}')
