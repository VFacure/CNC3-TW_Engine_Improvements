"""Usage: xref.py import NAME [ctx] | call VA | dis VA [n] | str TEXT"""
import sys, _deps
from pe import Image
im = Image(); cmd = sys.argv[1]
if cmd == 'import':
    ctx = int(sys.argv[3]) if len(sys.argv) > 3 else 0
    for va in im.xrefs_iat(sys.argv[2]):
        fs = im.func_start(va); print(f'--- {va:08x} in func ~{fs:08x}' if fs else f'--- {va:08x}')
        if ctx: print(im.dis(va - ctx, ctx // 2 + 6))
elif cmd == 'call':
    for va in im.xrefs_call(int(sys.argv[2], 16)): print(f'{va:08x} in ~{im.func_start(va):08x}')
elif cmd == 'dis':
    print(im.dis(int(sys.argv[2], 16), int(sys.argv[3]) if len(sys.argv) > 3 else 40))
elif cmd == 'str':
    s = sys.argv[2].encode(); m = im.mem; i = m.find(s + b'\0')
    while i != -1:
        va = im.base + i; print(f'string at {va:08x}; refs:', ' '.join(f'{x:08x}' for x in im.xrefs_imm(va))); i = m.find(s + b'\0', i + 1)
