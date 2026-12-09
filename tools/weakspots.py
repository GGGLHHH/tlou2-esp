"""weakspots: 只读。列出附近每个 NPC 的身体部位伤害倍率和「能不能爆头」开关（docs/findings.md 第 14、18 节）。
用法: python tools/weakspots.py [输出文件]
路径：角色 +0x258 碰撞体组 → +0x14 个数、+0x60 刚体数组（步长 0x110）→ 刚体 +0x78 部位定义
      → 定义 +0x00/+0x08 部位名列表，+0x30 → {倍率数组, 个数}，每项 {伤害类别 sid, float}。
NPC +0x2AF3 最高位 = 脚本 npc-enable-head-shots 的开关。
"""
import struct
import sys

from live import Game, iter_npcs
from t2r import Exe, fnv1a64

EXTRA = ['shotgun', 'crossbow', 'default', 'bullet', 'arrow', 'melee', 'explosion', 'fire', 'flame']


def main(argv):
    g = Game()
    names = Exe().word_dict()
    for w in EXTRA:
        names.setdefault(fnv1a64(w), w)

    def nm(q):
        return names.get(q, hex(q))

    lines = []
    me = g.u64(g.u64(g.base + 0x41227B0) + 8)
    mp = g.f32s(me + 0x130, 3)
    for idx, p in iter_npcs(g):
        pos = g.f32s(p + 0x130, 3)
        dist = sum((a - b) ** 2 for a, b in zip(pos, mp)) ** 0.5
        tsid = g.u64(p + 0x48)
        hs = (g.read(p + 0x2AF3, 1) or b'\0')[0]
        lines.append(f'NPC #{idx} {nm(tsid)} id={g.u32(p + 0x94)} 距离 {dist:.1f} m  能爆头={bool(hs & 0x80)} (+0x2AF3={hs:#04x})')
        cb = g.u64(p + 0x258)
        if not cb:
            lines.append('  没有碰撞体组')
            continue
        n, arr = g.u32(cb + 0x14), g.u64(cb + 0x60)
        seen = {}
        for i in range(min(n, 128)):
            d = g.u64(arr + i * 0x110 + 0x78)
            if not d or d in seen:
                continue
            tl, tn = g.u64(d), g.u32(d + 8)
            tags = [nm(g.u64(tl + j * 8)) for j in range(min(tn, 16))] if tl else []
            mm = g.u64(d + 0x30)
            mult = []
            if mm:
                ma, mc = g.u64(mm), g.u32(mm + 8)
                for j in range(min(mc, 16)):
                    k = g.u64(ma + j * 16)
                    f = struct.unpack('<f', g.read(ma + j * 16 + 8, 4))[0]
                    mult.append(f'{nm(k)}×{f:g}')
            seen[d] = 1
            lines.append(f'  {"/".join(tags) or "?"}: {", ".join(mult) or "无倍率表（=1）"}  [+0x18={nm(g.u64(d + 0x18))}]')
    out = '\n'.join(lines) or '附近没有 NPC'
    print(out)
    if argv:
        open(argv[0], 'w', encoding='utf-8').write(out + '\n')


if __name__ == '__main__':
    main(sys.argv[1:])
