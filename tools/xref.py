"""xref: 找 .text 里所有 rip 相对寻址到某段数据的位置（任意指令，含带立即数的），列出所在函数。只读磁盘文件。
用法: python tools/xref.py <rva 十六进制> [长度=8]
      python tools/xref.py call <函数 rva> [...]     # 谁调用了这个函数
"""
import sys
import numpy as np
from t2r import Exe

def xrefs(e, lo, size=8):
    t = np.frombuffer(e.text, dtype=np.uint8)
    n = len(t) - 8
    # 每个字节位置上的 disp32（小端）
    disp = (t[0:n].astype(np.int64) | (t[1:n + 1].astype(np.int64) << 8) | (t[2:n + 2].astype(np.int64) << 16)
            | (t[3:n + 3].astype(np.int64) << 24))
    disp = np.where(disp >= 1 << 31, disp - (1 << 32), disp)
    pos = np.arange(n, dtype=np.int64) + e.text_rva
    out = {}
    for imm in (0, 1, 4):   # disp 后面还跟着的立即数字节数
        tgt = pos + 4 + imm + disp
        for i in np.nonzero((tgt >= lo) & (tgt < lo + size))[0]:
            # modrm 在 disp 前一个字节，rip 相对寻址要求 mod=00 rm=101
            if i >= 1 and (int(t[i - 1]) & 0xC7) == 0x05:
                out.setdefault(int(pos[i]), (int(tgt[i]), imm))
    return sorted(out.items())

def callers(e, target):
    """所有 call / jmp rel32 到 target 的位置。"""
    t = np.frombuffer(e.text, dtype=np.uint8)
    n = len(t) - 8
    disp = (t[1:n + 1].astype(np.int64) | (t[2:n + 2].astype(np.int64) << 8) | (t[3:n + 3].astype(np.int64) << 16)
            | (t[4:n + 4].astype(np.int64) << 24))
    disp = np.where(disp >= 1 << 31, disp - (1 << 32), disp)
    pos = np.arange(n, dtype=np.int64) + e.text_rva
    hit = ((t[0:n] == 0xE8) | (t[0:n] == 0xE9)) & (pos + 5 + disp == target)
    return [int(pos[i]) for i in np.nonzero(hit)[0]]


if __name__ == '__main__':
    e = Exe()
    if sys.argv[1] == 'call':
        for tgt in sys.argv[2:]:
            sites = callers(e, int(tgt, 16))
            print(f'{tgt}: {len(sites)} 处调用: ' + ', '.join(f'{s:#x}(函数 {(e.func_start(s) or 0):#x})' for s in sites[:40]))
        sys.exit()
    lo = int(sys.argv[1], 16)
    size = int(sys.argv[2], 0) if len(sys.argv) > 2 else 8
    hits = xrefs(e, lo, size)
    funcs = {}
    for site, (tgt, imm) in hits:
        funcs.setdefault(e.func_start(site) or 0, []).append((site, tgt, imm))
    print(f'{len(hits)} 处引用，分布在 {len(funcs)} 个函数')
    for f, lst in sorted(funcs.items()):
        print(f'函数 {f:#x}: ' + ', '.join(f'disp@{s:#x}->+{t - lo:#x}' + (f'(imm{imm})' if imm else '') for s, t, imm in lst[:12]))
