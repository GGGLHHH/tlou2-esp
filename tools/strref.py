"""strref: 找引用某个字符串的代码，并把附近的指令打出来（开发菜单项的名字旁边就是它绑的全局变量）。只读磁盘文件。
用法: python tools/strref.py "<字符串>" [前几条=6] [后几条=14]
"""
import sys
from capstone import Cs, CS_ARCH_X86, CS_MODE_64
from capstone.x86 import X86_OP_MEM, X86_REG_RIP, X86_OP_IMM
from t2r import Exe

e = Exe()
text = sys.argv[1]
before = int(sys.argv[2]) if len(sys.argv) > 2 else 6
after = int(sys.argv[3]) if len(sys.argv) > 3 else 14
md = Cs(CS_ARCH_X86, CS_MODE_64)
md.detail = True
for srva in e.find_str(text):
    for site in e.lea_xrefs(srva, 8):
        fs = e.func_start(site) or site - 0x80
        start = max(fs, site - 0x60)
        ins_list = list(md.disasm(e.bytes(start, site - start + 0x90), start))
        # 从函数头线性反汇编可能和 site 对不上，找到包含 site 的那条
        idx = next((i for i, ins in enumerate(ins_list) if ins.address == site), None)
        if idx is None:
            ins_list = list(md.disasm(e.bytes(site, 0x90), site))
            idx = 0
        print(f'== "{text}" @ {srva:#x} 被 {site:#x} 引用（函数 {e.func_start(site) or 0:#x}）')
        for ins in ins_list[max(0, idx - before): idx + after]:
            note = ''
            for op in ins.operands:
                if op.type == X86_OP_MEM and op.mem.base == X86_REG_RIP:
                    tgt = ins.address + ins.size + op.mem.disp
                    sec = e.sec_of(tgt)
                    note = f'  ; [{tgt:#x}] {sec}'
                    if sec == '.rdata':
                        s = e.cstr(tgt, 60)
                        if len(s) >= 3 and all(32 <= ord(c) < 127 for c in s):
                            note += f' "{s}"'
                elif op.type == X86_OP_IMM and ins.mnemonic in ('call', 'jmp'):
                    note = f'  ; -> {op.imm:#x}'
            mark = '>>' if ins.address == site else '  '
            print(f'{mark} {ins.address:#010x}  {ins.mnemonic:<8} {ins.op_str}{note}')
