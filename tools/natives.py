"""natives: 列出 tlou-ii.exe 注册的全部脚本原生函数（名字哈希 -> 函数 RVA），名字用可执行文件里的字符串反查。
用法: python tools/natives.py [输出文件]            # 全表
      python tools/natives.py - 名字 [名字...]      # 只查这几个
"""
import sys
from t2r import Exe, fnv1a64

e = Exe()
nat = e.natives()
if len(sys.argv) > 2 and sys.argv[1] == '-':
    for nm in sys.argv[2:]:
        sid = fnv1a64(nm)
        hit = nat.get(sid)
        print(f'{nm}: sid {sid:#018x} ' + (f'obj {hit[0]:#x} func {hit[1]:#x}' if hit else '没注册'))
    sys.exit()
names = e.word_dict()
rows = sorted((func, sid, names.get(sid, '?')) for sid, (obj, func) in nat.items())
named = sum(1 for r in rows if r[2] != '?')
out = sys.argv[1] if len(sys.argv) > 1 else None
lines = [f'# tlou-ii.exe 时间戳 {e.timestamp:#x}；脚本原生函数 {len(rows)} 个，认出名字 {named} 个', '# func_rva\tsid\tname']
lines += [f'{func:#x}\t{sid:016x}\t{name}' for func, sid, name in rows]
if out:
    open(out, 'w', encoding='utf-8').write('\n'.join(lines) + '\n')
print(lines[0])
