"""aimtest: 「强制相机瞄准点」的写入试验。会写游戏内存，写前记原值、结束时恢复。
  exe+0x8F1D4F8  byte   开关（引擎的设置系统管着，脚本每帧续 30 毫秒）
  exe+0x8F1D500  vec4   世界坐标
用法: python tools/aimtest.py persist [毫秒=300]   # 点设在准星正前方 20 米（画面不动），看开关写成 1 以后能保持多久
"""
import struct
import sys
import time

from tlmem import WProc, find_pid
from live import Game, RVA_RENDER_CAMERAS

RVA_FORCE_FLAG = 0x8F1D4F8
RVA_FORCE_POINT = 0x8F1D500


def persist(ms=300):
    g = Game()
    w = WProc(g.pid)
    flag_a, point_a = g.base + RVA_FORCE_FLAG, g.base + RVA_FORCE_POINT
    orig_flag, orig_point = g.read(flag_a, 1), g.read(point_a, 16)
    cam = g.f32s(g.base + RVA_RENDER_CAMERAS + 0x10, 16)
    fwd, pos = cam[8:11], cam[12:15]
    ahead = [pos[i] + fwd[i] * 20.0 for i in range(3)]
    print(f'原值: 开关={orig_flag[0]} 点={struct.unpack("<4f", orig_point)}')
    print(f'相机位置 {tuple(round(x, 2) for x in pos)} 前向 {tuple(round(x, 3) for x in fwd)} -> 写入点 {tuple(round(x, 2) for x in ahead)}')
    cam0 = cam
    try:
        w.write(point_a, struct.pack('<4f', *ahead, 1.0))
        w.write(flag_a, b'\x01')
        t0 = time.perf_counter()
        seq, last, n = [], None, 0
        while (time.perf_counter() - t0) * 1000 < float(ms):
            v = g.read(flag_a, 1)[0]
            n += 1
            if v != last:
                seq.append((round((time.perf_counter() - t0) * 1000, 2), v))
                last = v
        print(f'采样 {n} 次；开关的变化（毫秒, 值）: {seq}')
        cam1 = g.f32s(g.base + RVA_RENDER_CAMERAS + 0x10, 16)
        print('这段时间相机矩阵最大变化:', max(abs(a - b) for a, b in zip(cam0, cam1)))
    finally:
        w.write(flag_a, orig_flag)
        w.write(point_a, orig_point)
        print(f'已恢复: 开关={g.read(flag_a, 1)[0]} 点={struct.unpack("<4f", g.read(point_a, 16))}')


# 瞄准相机的「瞄准请求」（player-aim-at-locator 写的那个全局）
#   +0x00 byte  启用（设置系统管着）      +0x08 句柄 16 字节   +0x18 挂点名哈希
#   +0x20 byte  用坐标而不是对象          +0x30 BoundFrame 0x50 字节：绑定 0x30 + 位置 xyzw(+0x60) + 四元数(+0x70)
#   +0x80 float 弹簧强度                  +0x84 float 转速（每秒转几个 90 度）   +0x88 byte 缓动曲线
RVA_AIM_REQ = 0x4104670


def bound_frame(pos):
    """没绑到任何刚体的 BoundFrame：世界坐标 = 本地坐标。"""
    binding = struct.pack('<II8x16x4f', 0x7FCCCCCC, 0x7FCCCCCC, 0.0, 0.0, 0.0, 1.0)
    return binding + struct.pack('<4f', pos[0], pos[1], pos[2], 1.0) + struct.pack('<4f', 0.0, 0.0, 0.0, 1.0)


def nearest_enemy_head(g, cam_pos, cam_fwd):
    """准星夹角最小的活着的敌人的头（眼睛和 headb 的中点）。"""
    from live import iter_npcs, joints, health, joint_index
    import math
    best = None
    for idx, p in iter_npcs(g):
        cur, mx = health(g, p)
        if cur is not None and cur <= 0:
            continue
        if (g.read(p + 0x200, 1) or b'\0')[0] not in (1, 3, 4, 5, 6):
            continue
        j = joints(g, p)
        if not j or 'locs' not in j:
            continue
        pts = [j['locs'][i][:3] for i in (joint_index(g, j, n) for n in ('l_eyeball', 'r_eyeball', 'headb')) if i >= 0 and j['valid'][i]]
        if len(pts) < 3:
            continue
        eye = [(pts[0][k] + pts[1][k]) * 0.5 for k in range(3)]
        head = [(eye[k] + pts[2][k]) * 0.5 for k in range(3)]
        d = [head[k] - cam_pos[k] for k in range(3)]
        dist = math.sqrt(sum(x * x for x in d)) or 1e-6
        ang = math.degrees(math.acos(max(-1.0, min(1.0, sum(d[k] * cam_fwd[k] for k in range(3)) / dist))))
        if best is None or ang < best[0]:
            best = (ang, head, idx, dist)
    return best


def track(seconds=90, speed=6.0, spring=0.0, out='logs/aimtest_track.csv'):
    """持续把瞄准请求指向准星附近的敌人头，记录相机朝向和目标方向的夹角。举枪时才会生效。"""
    import math
    g = Game()
    w = WProc(g.pid)
    req = g.base + RVA_AIM_REQ
    orig = g.read(req, 0x90)
    cam_a = g.base + RVA_RENDER_CAMERAS
    rows = []
    t0 = time.perf_counter()
    first = True
    try:
        while time.perf_counter() - t0 < float(seconds):
            cam = g.f32s(cam_a, 0x50 // 4)
            fov, fwd, pos = cam[0], cam[12:15], cam[16:19]
            tgt = nearest_enemy_head(g, pos, fwd)
            flag_before = g.read(req, 1)[0]
            if tgt:
                ang, head, idx, dist = tgt
                if first:
                    # 整个请求一次写好：句柄清零、用坐标、参数
                    body = bytearray(0x90)
                    body[0x20] = 1
                    body[0x30:0x80] = bound_frame(head)
                    struct.pack_into('<ff', body, 0x80, float(spring), float(speed))
                    w.write(req + 8, bytes(body[8:]))
                    first = False
                else:
                    w.write(req + 0x60, struct.pack('<4f', head[0], head[1], head[2], 1.0))
                w.write(req, b'\x01')
                rows.append((time.perf_counter() - t0, fov, ang, dist, idx, flag_before, *fwd))
            else:
                w.write(req, b'\x00')
                rows.append((time.perf_counter() - t0, fov, -1.0, -1.0, -1, flag_before, *fwd))
    finally:
        w.write(req, orig)
        print('已恢复请求原值，启用位 =', g.read(req, 1)[0])
    with open(out, 'w') as f:
        f.write('t,fov,err_deg,dist,npc,flag_before,fx,fy,fz\n')
        for r in rows:
            f.write(','.join(f'{x:.5f}' if isinstance(x, float) else str(x) for x in r) + '\n')
    print(f'{len(rows)} 行 -> {out}')
    analyze(out)


def analyze(path='logs/aimtest_track.csv'):
    """从记录里找「举枪」的时间段（FOV 变小），看夹角怎么收敛、收敛后晃多少。"""
    rows = [list(map(float, ln.split(','))) for ln in open(path).read().splitlines()[1:]]
    if not rows:
        print('没有数据')
        return
    fovs = [r[1] for r in rows]
    base = max(fovs)
    print(f'时长 {rows[-1][0]:.1f}s，采样 {len(rows)}（{len(rows) / max(rows[-1][0], 1e-6):.0f} Hz），FOV {min(fovs):.2f} ~ {base:.2f}')
    zeros = sum(1 for r in rows if r[5] == 0 and r[2] >= 0)
    print(f'写完 1 以后下一轮读到启用位变回 0 的次数：{zeros} / {len(rows)}')
    moving = sum(1 for a, b in zip(rows, rows[1:]) if abs(a[6] - b[6]) + abs(a[7] - b[7]) + abs(a[8] - b[8]) > 1e-6)
    print(f'相机朝向发生变化的采样数：{moving}')
    # 举枪段：FOV 比基准小 1 度以上
    segs, cur = [], None
    for i, r in enumerate(rows):
        aiming = r[1] < base - 1.0
        if aiming and cur is None:
            cur = i
        if not aiming and cur is not None:
            segs.append((cur, i))
            cur = None
    if cur is not None:
        segs.append((cur, len(rows)))
    print(f'举枪段 {len(segs)} 个')
    for a, b in segs:
        seg = [r for r in rows[a:b] if r[2] >= 0]
        if len(seg) < 20:
            continue
        t_a = seg[0][0]
        errs = [r[2] for r in seg]
        conv = next((r[0] - t_a for r in seg if r[2] < 0.5), None)
        tail = [r[2] for r in seg if r[0] - t_a > (conv or 0) + 0.3]
        print(f'  {t_a:7.2f}s 起 {seg[-1][0] - t_a:5.2f}s：夹角 起始 {errs[0]:6.2f}° 最小 {min(errs):.3f}° 结束 {errs[-1]:.3f}°；'
              f'降到 0.5° 用时 {"%.3fs" % conv if conv is not None else "没到"}；'
              + (f'之后 平均 {sum(tail) / len(tail):.3f}° 最大 {max(tail):.3f}°（{len(tail)} 个样本）' if tail else '之后没有样本'))


if __name__ == '__main__':
    {'persist': persist, 'track': track, 'analyze': analyze}[sys.argv[1]](*sys.argv[2:])
