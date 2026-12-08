"""aimreport: 分析 tlou2_esp_aim.csv（程序逐帧记的自瞄数据）。
用法: python tools/aimreport.py [csv=build/Release/tlou2_esp_aim.csv] [详细打印第几次锁定]
列: lock,ms,fov,err,err_right,err_up,dist,aiming,flag,cam xyz,fwd xyz,tgt xyz,npc xyz
err_right 正 = 目标在准星右边，err_up 正 = 目标在准星上面（单位：度）。
"""
import math
import sys
from collections import defaultdict

path = sys.argv[1] if len(sys.argv) > 1 else 'build/Release/tlou2_esp_aim.csv'
detail = int(sys.argv[2]) if len(sys.argv) > 2 else None
locks = defaultdict(list)
meta = {}
for ln in open(path, encoding='utf-8', errors='replace'):
    ln = ln.strip()
    if ln.startswith('# lock'):
        p = ln.split()
        meta[int(p[2])] = ln[2:]
        continue
    if not ln or ln.startswith('lock'):
        continue
    v = ln.split(',')
    locks[int(v[0])].append([float(x) for x in v[1:]])

def med(a):
    a = sorted(a)
    return a[len(a) // 2] if a else float('nan')

print(f'锁定 {len(locks)} 次，共 {sum(len(v) for v in locks.values())} 帧')
rows_all = []
for k in sorted(locks):
    rows = locks[k]
    aim = [r for r in rows if r[6] >= 0.5]         # aiming
    if len(aim) < 15:
        print(f'#{k}: {len(rows)} 帧，举枪 {len(aim)} 帧（太短，略） | {meta.get(k, "")}')
        continue
    tail = aim[len(aim) // 2:]                      # 后半段：应该已经转到位了
    er, eu, ee = [r[3] for r in tail], [r[4] for r in tail], [r[2] for r in tail]
    dist = med([r[5] for r in tail])
    # 目标在这段时间里动了多少、相机转了多少
    t0, t1 = tail[0], tail[-1]
    dt = max((t1[0] - t0[0]) / 1000.0, 1e-3)
    tgt_move = math.dist(t0[14:17], t1[14:17])
    fov = med([r[1] for r in tail])
    first = aim[0]
    print(f'#{k}: 举枪 {len(aim)} 帧 {(aim[-1][0] - aim[0][0]) / 1000:.2f}s 距离 {dist:5.1f}m FOV {fov:.1f} | 举枪瞬间偏差 右 {first[3]:+6.2f}° 上 {first[4]:+6.2f}° | '
          f'后半段 右 {med(er):+6.2f}° (范围 {min(er):+.2f}~{max(er):+.2f}) 上 {med(eu):+6.2f}° (范围 {min(eu):+.2f}~{max(eu):+.2f}) 夹角中位 {med(ee):.2f}° | 目标速度 {tgt_move / dt:.1f} m/s | {meta.get(k, "")[-40:]}')
    rows_all.append((dist, med(er), med(eu), med(ee), tgt_move / dt, fov))
if rows_all:
    print('\n按距离排（看偏差是不是随距离变）：距离 m | 右偏° | 上偏° | 换算成米：右 / 上')
    for d, r, u, e, sp, fov in sorted(rows_all):
        print(f'  {d:6.1f} | {r:+6.2f} | {u:+6.2f} | {d * math.tan(math.radians(r)):+.3f} / {d * math.tan(math.radians(u)):+.3f}   (目标 {sp:.1f} m/s, FOV {fov:.0f})')
if detail is not None and detail in locks:
    print(f'\n第 {detail} 次锁定逐帧（每 5 帧一行）: ms fov err 右 上 距离 举枪 启用位')
    for r in locks[detail][::5]:
        print(f'  {r[0]:7.0f} {r[1]:6.2f} {r[2]:6.2f} {r[3]:+7.2f} {r[4]:+7.2f} {r[5]:6.2f} {int(r[6])} {int(r[7])}')
