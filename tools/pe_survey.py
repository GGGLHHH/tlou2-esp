"""pe_survey: 静态看一眼 tlou-ii.exe —— 节表、导入、RTTI 类名、关键字符串。只读磁盘文件。
用法: python tools/pe_survey.py <exe> <输出目录>
"""
import re, struct, sys, os, collections

path, outdir = sys.argv[1], sys.argv[2]
os.makedirs(outdir, exist_ok=True)
data = open(path, 'rb').read()
e_lfanew = struct.unpack_from('<I', data, 0x3C)[0]
assert data[e_lfanew:e_lfanew+4] == b'PE\0\0'
nsec, = struct.unpack_from('<H', data, e_lfanew + 6)
timestamp, = struct.unpack_from('<I', data, e_lfanew + 8)
optsz, = struct.unpack_from('<H', data, e_lfanew + 20)
opt = e_lfanew + 24
magic, = struct.unpack_from('<H', data, opt)
entry, = struct.unpack_from('<I', data, opt + 16)
imagebase, = struct.unpack_from('<Q', data, opt + 24)
sizeofimage, = struct.unpack_from('<I', data, opt + 56)
print(f'magic={magic:#x} entry_rva={entry:#x} imagebase={imagebase:#x} sizeofimage={sizeofimage:#x} timestamp={timestamp:#x} sections={nsec}')
ddir = opt + 112
dirs = [struct.unpack_from('<II', data, ddir + i * 8) for i in range(16)]
names = ['export','import','resource','exception','security','reloc','debug','arch','globalptr','tls','loadcfg','boundimp','iat','delayimp','clr','resv']
print('dirs:', ', '.join(f'{n}={rva:#x}+{sz:#x}' for n, (rva, sz) in zip(names, dirs) if rva))
secs = []
so = opt + optsz
for i in range(nsec):
    name = data[so:so+8].rstrip(b'\0').decode('latin1')
    vsize, va, rawsize, rawptr = struct.unpack_from('<IIII', data, so + 8)
    chars, = struct.unpack_from('<I', data, so + 36)
    secs.append((name, va, vsize, rawptr, rawsize, chars))
    flags = ''.join(c for c, bit in (('R', 0x40000000), ('W', 0x80000000), ('X', 0x20000000), ('c', 0x20), ('i', 0x40), ('u', 0x80)) if chars & bit)
    print(f'  {name:<10} va={va:#010x} vsize={vsize:#010x} raw={rawptr:#010x} rawsize={rawsize:#010x} {flags}')
    so += 40

def rva2off(rva):
    for name, va, vsize, rawptr, rawsize, chars in secs:
        if va <= rva < va + max(vsize, rawsize):
            d = rva - va
            return rawptr + d if d < rawsize else None
    return None

def off2rva(off):
    for name, va, vsize, rawptr, rawsize, chars in secs:
        if rawptr <= off < rawptr + rawsize:
            return va + off - rawptr
    return None

def cstr(off, maxlen=256):
    end = data.find(b'\0', off, off + maxlen)
    return data[off:end].decode('latin1') if end >= 0 else ''

# 导入表
imp_rva = dirs[1][0]
dlls = []
if imp_rva:
    o = rva2off(imp_rva)
    while o is not None:
        oft, _, _, name_rva, ft = struct.unpack_from('<IIIII', data, o)
        if not name_rva:
            break
        no = rva2off(name_rva)
        cnt = 0
        t = rva2off(oft or ft)
        while t is not None and struct.unpack_from('<Q', data, t)[0]:
            cnt += 1; t += 8
        dlls.append(f'{cstr(no)}({cnt})')
        o += 20
print('imports:', ' '.join(dlls))

# 调试目录里的 PDB 路径
dbg_rva, dbg_sz = dirs[6]
if dbg_rva:
    o = rva2off(dbg_rva)
    for i in range(dbg_sz // 28):
        typ, sz, addr, ptr = struct.unpack_from('<IIII', data, o + i * 28 + 12)
        if typ == 2 and data[ptr:ptr+4] == b'RSDS':
            print('pdb:', cstr(ptr + 24, 400))

# RTTI 类型描述符 .?AV / .?AU
rtti = sorted(set(m.group(0).decode('latin1') for m in re.finditer(rb'\.\?A[VU][A-Za-z0-9_@?$]{2,200}@@', data)))
print('rtti names:', len(rtti))
open(os.path.join(outdir, 'rtti_names.txt'), 'w', encoding='utf-8').write('\n'.join(rtti))

# 所有可打印字符串（>=5）带文件偏移 / RVA
strs = []
for m in re.finditer(rb'[\x20-\x7e]{5,300}', data):
    strs.append((m.start(), m.group(0).decode('latin1')))
print('ascii strings:', len(strs))
with open(os.path.join(outdir, 'strings.txt'), 'w', encoding='utf-8') as f:
    for off, s in strs:
        rva = off2rva(off)
        f.write(f'{(rva if rva is not None else -1):#x}\t{s}\n')

kw = ['NdGameObject', 'Character', 'Npc', 'Player', 'Infected', 'Buddy', 'Faction', 'TypeFactory', 'ProcessMgr', 'process-', 'Camera', 'camera', 'aim', 'Aim', 'head', 'Joint', 'joint', 'health', 'Health', 'listen', 'debug', 'Debug', 'DevMenu', 'leaderboard', 'Leaderboard', 'daily', 'Daily']
cnt = collections.Counter()
for off, s in strs:
    for k in kw:
        if k in s:
            cnt[k] += 1
print('keyword hits:', dict(cnt))
