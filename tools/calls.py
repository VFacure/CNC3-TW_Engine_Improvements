"""Lists the calls made by a function. Usage: calls.py FUNC_VA [--max 4000]
Walks the function by following branches (not a linear sweep), stops at rets/jmps out.
Direct calls are named from tools/names.json and RTTI; virtual calls through a global object
(mov ecx,[G] ... call [reg+off]) are shown as G->vtable+off."""
import argparse, json, struct, _deps, capstone
from pathlib import Path
from pe import Image
X = capstone.x86
ROOT = Path(__file__).resolve().parent.parent

def names():
    n = {}
    rt = ROOT / 'build' / 'rtti.json'
    if rt.exists():
        for cls, vts in json.loads(rt.read_text()).items():
            for vt in vts:
                for k, f in enumerate(vt['slots']): n.setdefault(f, f'{cls}::v{k}')
    nf = ROOT / 'tools' / 'names.json'
    if nf.exists(): n.update({int(k, 16): v for k, v in json.loads(nf.read_text()).items()})
    return n

def walk(im, start, limit=4000):
    seen = set(); todo = [start]; insns = {}
    while todo and len(insns) < limit:
        a = todo.pop()
        while a not in seen and im.text_lo <= a < im.text_hi:
            ins = next(im.md.disasm(im.read(a, 16), a, 1), None)
            if not ins: break
            seen.add(a); insns[a] = ins
            g = set(ins.groups)
            if X.X86_GRP_RET in g: break
            if X.X86_GRP_JUMP in g:
                op = ins.operands[0] if ins.operands else None
                if op is not None and op.type == X.X86_OP_IMM:
                    if ins.mnemonic == 'jmp':
                        if abs(op.imm - start) > 0x20000 or op.imm < start - 0x100: break   # tail jump out
                        a = op.imm; continue
                    todo.append(op.imm)
                elif ins.mnemonic == 'jmp': break
            a += ins.size
    return [insns[k] for k in sorted(insns)]

def main():
    ap = argparse.ArgumentParser(); ap.add_argument('va'); ap.add_argument('--max', type=int, default=4000); a = ap.parse_args()
    im = Image(); nm = names(); start = int(a.va, 16)
    ins = walk(im, start, a.max)
    print(f'{start:08x}: {len(ins)} instructions, {ins[-1].address - start + ins[-1].size if ins else 0} bytes span')
    last_g = {}   # reg -> global VA loaded
    for i in ins:
        if i.mnemonic == 'mov' and len(i.operands) == 2 and i.operands[0].type == X.X86_OP_REG and i.operands[1].type == X.X86_OP_MEM \
           and i.operands[1].mem.base == 0 and i.operands[1].mem.index == 0:
            last_g[i.operands[0].reg] = i.operands[1].mem.disp
        if i.mnemonic != 'call': continue
        op = i.operands[0]
        if op.type == X.X86_OP_IMM:
            print(f'  {i.address:08x} call {op.imm:08x} {nm.get(op.imm, "")}')
        elif op.type == X.X86_OP_MEM and op.mem.base == 0 and op.mem.disp in im.iat_by_va:
            print(f'  {i.address:08x} call [{im.iat_by_va[op.mem.disp]}]')
        elif op.type == X.X86_OP_MEM:
            g = last_g.get(X.X86_REG_ECX)
            print(f'  {i.address:08x} call {i.op_str}' + (f'   ; ecx from [{g:08x}]' if g else ''))
        else:
            print(f'  {i.address:08x} call {i.op_str}')

if __name__ == '__main__': main()
