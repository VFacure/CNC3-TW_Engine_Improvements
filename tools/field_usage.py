"""Usage: field_usage.py GLOBAL_VA -- counts [reg+off] accesses right after `mov reg,[GLOBAL]`."""
import sys, collections, _deps, capstone
from pe import Image
im = Image(); g = int(sys.argv[1], 16); X = capstone.x86
refs = im.xrefs_imm(g); offs = collections.Counter(); ex = {}
for r in refs:
    for back in (1, 2):
        st = r - back
        ins = list(im.md.disasm(im.read(st, 64), st, 6))
        if not ins or ins[0].size != back + 4 or ins[0].mnemonic != 'mov' or ins[0].operands[0].type != X.X86_OP_REG: continue
        reg = ins[0].operands[0].reg
        for i in ins[1:4]:
            for op in i.operands:
                if op.type == X.X86_OP_MEM and op.mem.base == reg and op.mem.index == 0:
                    k = (i.mnemonic, op.mem.disp); offs[k] += 1; ex.setdefault(k, i.address)
        break
print(len(refs), 'refs')
for (m, d), c in offs.most_common(int(sys.argv[2]) if len(sys.argv) > 2 else 25): print(f'{c:5} {m:6} +0x{d:x}  e.g. {ex[(m, d)]:08x}')
