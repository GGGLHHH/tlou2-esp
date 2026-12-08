"""projrec: 只读记录器。盯着引擎的进程记录表，有新对象生成就认类型；类型名带 Projectile / Bullet / Arrow 的，
把它活着期间每一轮的内存都存下来（找位置、速度这些字段用）。不写内存、不注入。
用法: python tools/projrec.py [秒数=600] [输出目录=logs/proj] [slow]
      带 slow：每轮歇 0.5 毫秒（约 1 kHz，省 CPU，边玩边挂着用），只存有飞行时间的子弹（名字带 Bullet、不带 Instant 的）。
      一个对象最多存 800 帧，跟了 3 秒还没消失的就存盘放手（2026-12-08 挂了 9 分钟内存耗尽：扔在地上的瓶子砖块一直被跟着）

进程记录表：每条 0x60 字节，+0x08 = Process*，Process+0x80 指回这条记录。表在玩家句柄节点所在的那块内存里。
"""
import os
import struct
import sys
import time

import numpy as np

from live import Game, RVA_PLAYER_HANDLE, RVA_RENDER_CAMERAS
from t2r import Exe

REC = 0x60
DUMP = 0xC00


def main(seconds=600.0, outdir='logs/proj', mode=''):
    slow = mode == 'slow'
    os.makedirs(outdir, exist_ok=True)
    names = Exe().word_dict()
    g = Game()
    node = g.u64(g.base + RVA_PLAYER_HANDLE)
    # 记录表的范围：在玩家节点前后各 1MB 里找有效记录（Process+0x80 指回记录），取最低和最高
    win = 0x100000
    start = node - (win // REC) * REC
    lo_rec = hi_rec = node
    for off in range(0, 2 * win, 0x10000):
        base = start + off - (off % REC)
        b = g.read(base, 0x10000 + REC)
        if not b:
            continue
        for k in range(0, len(b) - REC + 1, REC):
            p0, p8 = struct.unpack_from('<QQ', b, k)
            if p8 and p0 == p8 and 0x10000 < p8 < 0x7FFFFFFFFFFF and g.u64(p8 + 0x80) == base + k:
                lo_rec = min(lo_rec, base + k)
                hi_rec = max(hi_rec, base + k)
    first = lo_rec - 64 * REC
    n = (hi_rec - first) // REC + 2048       # 表会往后长，多读一段
    while n > 0 and g.read(first, n * REC) is None:
        n -= 256                              # 读到没提交的页就缩短
    print(f'记录表 {first:#x} 起，有效记录 {lo_rec:#x} ~ {hi_rec:#x}，每轮读 {n} 条（{n * REC / 1024:.0f} KB）', flush=True)

    def read_col():
        b = g.read(first, n * REC)
        return None if b is None else np.frombuffer(b, dtype='<u8').reshape(-1, REC // 8)[:, 1].copy()

    prev = read_col()
    spawn_count = {}
    tracked = {}          # 记录序号 -> {ptr, type, frames:[(t, cam, bytes)]}
    saved = 0
    t0 = time.perf_counter()
    loops = 0
    while time.perf_counter() - t0 < float(seconds):
        cur = read_col()
        if cur is None:
            print('读不到游戏内存，游戏可能退出了', flush=True)
            break
        loops += 1
        now = time.perf_counter() - t0
        changed = np.nonzero(cur != prev)[0]
        for i in changed:
            i = int(i)
            p = int(cur[i])
            if i in tracked and tracked[i]['ptr'] != p:
                tr = tracked.pop(i)
                if len(tr['frames']) >= 2:
                    fn = os.path.join(outdir, f'{saved:04d}_{tr["type"]}_{tr["id"]}.npz')
                    np.savez_compressed(fn, t=np.array([f[0] for f in tr['frames']]), cam=np.array([f[1] for f in tr['frames']], dtype='<f4'),
                                        mem=np.frombuffer(b''.join(f[2] for f in tr['frames']), dtype=np.uint8).reshape(len(tr['frames']), -1), ptr=tr['ptr'])
                    saved += 1
                    print(f'[{now:7.2f}] 存了 {tr["type"]} id {tr["id"]}：{len(tr["frames"])} 帧，活了 {tr["frames"][-1][0] - tr["frames"][0][0]:.3f} 秒', flush=True)
            if not (0x10000 < p < 0x7FFFFFFFFFFF):
                continue
            head = g.read(p, 0x100)
            if not head or struct.unpack_from('<Q', head, 0x80)[0] != first + i * REC:
                continue
            sid = struct.unpack_from('<Q', head, 0x48)[0]
            tname = names.get(sid, hex(sid))
            spawn_count[tname] = spawn_count.get(tname, 0) + 1
            wanted = ('Bullet' in tname and 'Instant' not in tname) if slow else (any(k in tname for k in ('Projectile', 'Bullet', 'Arrow', 'Rocket')) or tname.startswith('0x'))
            if wanted and saved < 80:
                if i not in tracked and len(tracked) < 64:
                    tracked[i] = {'ptr': p, 'type': tname, 'id': struct.unpack_from('<I', head, 0x94)[0], 'frames': []}
                    print(f'[{now:7.2f}] 新对象 {tname} id {tracked[i]["id"]} @ {p:#x}', flush=True)
        if tracked:
            cam = g.f32s(g.base + RVA_RENDER_CAMERAS + 0x10, 16) or (0.0,) * 16
            for i, tr in tracked.items():
                b = g.read(tr['ptr'], DUMP)
                if b and len(tr['frames']) < 800:
                    tr['frames'].append((now, cam, b))
            # 跟了 3 秒还在的：存盘、放手
            for i in [i for i, tr in tracked.items() if tr['frames'] and now - tr['frames'][0][0] > 3.0]:
                tr = tracked.pop(i)
                fn = os.path.join(outdir, f'{saved:04d}_{tr["type"]}_{tr["id"]}.npz')
                np.savez_compressed(fn, t=np.array([f[0] for f in tr['frames']]), cam=np.array([f[1] for f in tr['frames']], dtype='<f4'),
                                    mem=np.frombuffer(b''.join(f[2] for f in tr['frames']), dtype=np.uint8).reshape(len(tr['frames']), -1), ptr=tr['ptr'])
                saved += 1
                print(f'[{now:7.2f}] 存了 {tr["type"]} id {tr["id"]}：{len(tr["frames"])} 帧（跟满 3 秒，放手）', flush=True)
        prev = cur
        if slow:
            time.sleep(0.0005)
    print(f'结束：跑了 {time.perf_counter() - t0:.0f} 秒 {loops} 轮（{loops / max(time.perf_counter() - t0, 1e-6):.0f} Hz），存了 {saved} 个对象', flush=True)
    print('这段时间新生成的对象类型（次数）:', sorted(spawn_count.items(), key=lambda kv: -kv[1])[:60], flush=True)


if __name__ == '__main__':
    main(*sys.argv[1:])