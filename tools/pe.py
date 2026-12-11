"""Small helpers over the game image: IAT lookup, import xrefs, disassembly at a VA."""
import struct, _deps, pefile, capstone

class Image:
    def __init__(self, path=None):
        self.path = str(path or _deps.EXE)
        self.pe = pefile.PE(self.path)
        self.base = self.pe.OPTIONAL_HEADER.ImageBase
        self.mem = self.pe.get_memory_mapped_image()
        self.md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
        self.md.detail = True
        t = [s for s in self.pe.sections if s.Name.startswith(b'.text')][0]
        self.text_lo, self.text_hi = self.base + t.VirtualAddress, self.base + t.VirtualAddress + t.Misc_VirtualSize
        self.iat = {}
        for e in self.pe.DIRECTORY_ENTRY_IMPORT:
            for i in e.imports:
                if i.name: self.iat[i.name.decode()] = i.address
        self.iat_by_va = {v: k for k, v in self.iat.items()}

    def read(self, va, n): o = va - self.base; return self.mem[o:o+n]
    def u32(self, va): return struct.unpack('<I', self.read(va, 4))[0]
    def text(self): return self.read(self.text_lo, self.text_hi - self.text_lo)

    def xrefs_iat(self, name):
        """VAs of instructions that reference the IAT slot of an import (call [x], jmp [x], mov r,[x])."""
        slot = struct.pack('<I', self.iat[name]); t = self.text(); out = []; i = t.find(slot)
        while i != -1:
            va = self.text_lo + i
            for back in (2, 1):           # FF 15 / FF 25 / 8B xx / A1
                ins = list(self.md.disasm(self.read(va - back, 8), va - back, 1))
                if ins and ins[0].size == back + 4: out.append(ins[0].address); break
            i = t.find(slot, i + 1)
        return out

    def xrefs_call(self, target):
        """VAs of direct E8/E9 rel32 calls/jumps to target."""
        t = self.text(); out = []
        for op in (0xE8, 0xE9):
            i = t.find(bytes([op]))
            while i != -1:
                if i + 5 <= len(t) and self.text_lo + i + 5 + struct.unpack_from('<i', t, i + 1)[0] == target:
                    out.append(self.text_lo + i)
                i = t.find(bytes([op]), i + 1)
        return sorted(out)

    def xrefs_imm(self, value):
        """VAs in .text where a 32-bit immediate/displacement equals value (raw byte search)."""
        t = self.text(); p = struct.pack('<I', value); out = []; i = t.find(p)
        while i != -1: out.append(self.text_lo + i); i = t.find(p, i + 1)
        return out

    def func_start(self, va, limit=0x4000):
        """Heuristic: walk back to the previous CC/C3 padding + common prologue."""
        for a in range(va, va - limit, -1):
            b = self.read(a - 1, 1)[0]
            if b in (0xCC, 0xC3) and self.read(a, 1)[0] in (0x55, 0x83, 0x81, 0x53, 0x56, 0x57, 0x6A, 0x8B, 0x51, 0x64, 0xA1, 0xB8, 0x68):
                if b == 0xCC or self.read(a - 2, 1)[0] == 0xCC or True:
                    return a
        return None

    def dis(self, va, n=40):
        out = []
        for ins in self.md.disasm(self.read(va, n * 8), va, n):
            note = ''
            for op in ins.operands:
                if op.type == capstone.x86.X86_OP_MEM and op.mem.base == 0 and op.mem.index == 0 and op.mem.disp in self.iat_by_va:
                    note = '  ; ' + self.iat_by_va[op.mem.disp]
            out.append(f'{ins.address:08x}  {ins.mnemonic:6} {ins.op_str}{note}')
        return '\n'.join(out)

    def cstr(self, va, n=200):
        b = self.read(va, n); return b[:b.find(b'\0')].decode('latin1')
