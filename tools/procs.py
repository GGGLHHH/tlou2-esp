"""procs: 只读。列出引擎进程记录表里现在活着的对象（按类型统计），或者把某一类对象的关键字段打出来。
用法: python tools/procs.py types [过滤词]
      python tools/procs.py dump <类型名> [最多几个=6] [读多少字节=0x800]   # 打出位置和所有能认出名字的 sid 字段
进程记录表：每条 0x60，+0x08 = Process*，Process+0x80 指回记录；玩家句柄节点就在表里（docs/findings.md 第 12 节）。
"""
import collections
import struct
import sys

from live import Game, RVA_PLAYER_HANDLE
from t2r import Exe

REC = 0x60


def records(g):
    node = g.u64(g.base + RVA_PLAYER_HANDLE)
    win = 0x100000
    start = node - (win // REC) * REC
    out = []
    for off in range(0, 2 * win, 0x10000):
        base = start + off - (off % REC)
        b = g.read(base, 0x10000 + REC)
        if not b:
            continue
        for k in range(0, len(b) - REC + 1, REC):
            p0, p8 = struct.unpack_from('<QQ', b, k)
            if p8 and p0 == p8 and 0x10000 < p8 < 0x7FFFFFFFFFFF:
                out.append((base + k, p8))
    seen = set()
    res = []
    for rec, p in out:
        if p in seen:
            continue
        head = g.read(p, 0x98)
        if head and struct.unpack_from('<Q', head, 0x80)[0] == rec:
            seen.add(p)
            res.append((rec, p, struct.unpack_from('<Q', head, 0x48)[0], struct.unpack_from('<I', head, 0x94)[0]))
    return res


def main(argv):
    g = Game()
    names = Exe().word_dict()
    recs = records(g)
    cmd = argv[0] if argv else 'types'
    if cmd == 'types':
        flt = argv[1].lower() if len(argv) > 1 else ''
        c = collections.Counter(names.get(t, hex(t)) for _, _, t, _ in recs)
        print(f'活着的对象 {len(recs)} 个，{len(c)} 种')
        for n, k in c.most_common():
            if flt in n.lower():
                print(f'  {k:5d}  {n}')
    elif cmd == 'dump':
        want = argv[1]
        limit = int(argv[2]) if len(argv) > 2 else 6
        size = int(argv[3], 0) if len(argv) > 3 else 0x800
        me = g.u64(g.u64(g.base + RVA_PLAYER_HANDLE) + 8)
        mp = g.f32s(me + 0x130, 3)
        shown = 0
        for rec, p, t, pid in recs:
            if names.get(t, hex(t)) != want:
                continue
            raw = g.read(p, size)
            if not raw:
                continue
            pos = struct.unpack_from('<3f', raw, 0x130)
            d = sum((a - b) ** 2 for a, b in zip(pos, mp)) ** 0.5
            sids = []
            for off in range(0, size - 7, 8):
                v = struct.unpack_from('<Q', raw, off)[0]
                if v in names and off not in (0x48,):
                    sids.append(f'+{off:#x}={names[v]}')
            print(f'{want} id {pid} @ {p:#x} 位置 ({pos[0]:.1f}, {pos[1]:.1f}, {pos[2]:.1f}) 离玩家 {d:.1f} 米')
            print('   ', ' '.join(sids))
            shown += 1
            if shown >= limit:
                break
        print(f'共打出 {shown} 个')


if __name__ == '__main__':
    main(sys.argv[1:])
