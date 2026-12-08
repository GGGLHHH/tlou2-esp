"""disasm: 反汇编磁盘上 tlou-ii.exe 的一段（capstone），标出 rip 相对目标、字符串和调用目标。
用法: python tools/disasm.py <rva 十六进制> [最多指令数=80] [--func 从函数起点开始、到这个展开片段结束]
      python tools/disasm.py <rva> --to <结束 rva>     # 线性反汇编一段（函数被拆成多个展开片段时用）
"""
import sys
from capstone import Cs, CS_ARCH_X86, CS_MODE_64
from capstone.x86 import X86_OP_MEM, X86_REG_RIP, X86_OP_IMM
from t2r import Exe

def disasm(e, rva, maxn=80, whole_func=False, out=print):
    md = Cs(CS_ARCH_X86, CS_MODE_64)
    md.detail = True
    start = rva
    end = None
    if whole_func:
        fs = e.func_start(rva)
        if fs is not None:
            start, end = fs, e.func_end(fs)
    size = (end - start) if end else maxn * 15
    code = e.bytes(start, size)
    n = 0
    for ins in md.disasm(code, start):
        note = ''
        for op in ins.operands:
            if op.type == X86_OP_MEM and op.mem.base == X86_REG_RIP:
                tgt = ins.address + ins.size + op.mem.disp
                sec = e.sec_of(tgt)
                note = f'  ; [{tgt:#x}] {sec}'
                if sec == '.rdata':
                    s = e.cstr(tgt, 80)
                    if len(s) >= 4 and all(32 <= ord(c) < 127 for c in s):
                        note += f' "{s}"'
            elif op.type == X86_OP_IMM and ins.mnemonic in ('call', 'jmp'):
                note = f'  ; -> {op.imm:#x}'
        out(f'{ins.address:#010x}  {ins.mnemonic:<8} {ins.op_str}{note}')
        n += 1
        if not end and n >= maxn:
            break
        if not whole_func and ins.mnemonic in ('ret', 'int3') and n > 3:
            break

def disasm_range(e, start, end, out=print):
    md = Cs(CS_ARCH_X86, CS_MODE_64)
    md.detail = True
    code = e.bytes(start, end - start)
    off = 0
    while off < len(code):
        got = False
        for ins in md.disasm(code[off:], start + off):
            got = True
            note = ''
            for op in ins.operands:
                if op.type == X86_OP_MEM and op.mem.base == X86_REG_RIP:
                    tgt = ins.address + ins.size + op.mem.disp
                    sec = e.sec_of(tgt)
                    note = f'  ; [{tgt:#x}] {sec}'
                    if sec == '.rdata':
                        s = e.cstr(tgt, 80)
                        if len(s) >= 4 and all(32 <= ord(c) < 127 for c in s):
                            note += f' "{s}"'
                elif op.type == X86_OP_IMM and ins.mnemonic in ('call', 'jmp'):
                    note = f'  ; -> {op.imm:#x}'
            if ins.mnemonic != 'int3':
                out(f'{ins.address:#010x}  {ins.mnemonic:<8} {ins.op_str}{note}')
            off = ins.address + ins.size - start
        if not got:
            off += 1


if __name__ == '__main__':
    e = Exe()
    rva = int(sys.argv[1], 16)
    if '--to' in sys.argv:
        disasm_range(e, rva, int(sys.argv[sys.argv.index('--to') + 1], 16))
        sys.exit()
    maxn = int(sys.argv[2]) if len(sys.argv) > 2 and not sys.argv[2].startswith('--') else 80
    disasm(e, rva, maxn, '--func' in sys.argv)
