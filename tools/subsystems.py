"""Finds subsystem registrations `push "TheXxx"; push &global; call create` and prints global -> name.
Writes build/subsystems.json."""
import json, _deps, capstone
from pe import Image
im = Image(); X = capstone.x86; out = {}
t = im.text(); i = t.find(b'\x68')
data_lo = im.base + [s for s in im.pe.sections if s.Name.startswith(b'.data')][0].VirtualAddress
while i != -1:
    va = im.text_lo + i
    ins = list(im.md.disasm(im.read(va, 20), va, 3))
    if len(ins) == 3 and ins[0].mnemonic == 'push' and ins[1].mnemonic == 'push' and ins[2].mnemonic == 'call' \
       and ins[0].operands[0].type == X.X86_OP_IMM and ins[1].operands[0].type == X.X86_OP_IMM:
        s, g = ins[0].operands[0].imm, ins[1].operands[0].imm
        if im.base < s < data_lo and g >= data_lo:
            try: name = im.cstr(s, 64)
            except Exception: name = ''
            if name.startswith('The') and name.isidentifier(): out[f'{g:08x}'] = name
    i = t.find(b'\x68', i + 1)
json.dump(out, open('build/subsystems.json', 'w'), indent=0)
for g, n in sorted(out.items()): print(g, n)
