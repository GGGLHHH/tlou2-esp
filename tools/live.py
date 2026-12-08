"""live: 对正在运行的 tlou-ii.exe 做只读核对（ReadProcessMemory），不写内存、不注入。
用法: python tools/live.py probe
"""
import ctypes as C
import ctypes.wintypes as W
import struct
import sys

from tlmem import Proc, find_pid, k32
from t2r import fnv1a64

# v1.6.10721.0105（PE 时间戳 0x687DF976）
RVA_PLAYER_HANDLE = 0x41227B0     # {节点指针, ...}；Process* = [节点+8]
RVA_PLAYER_ID = 0x41227B8         # 要等于 Process+0x94
RVA_COMPONENTS = 0x4250BB0        # EngineComponents 表：Get(i) = table[i]
RVA_RENDER_CAMERAS = 0x834F2C0    # 每项 0x420
CAM_STRIDE = 0x420

TYPE_NAMES = ['Player', 'PlayerBase', 'Npc', 'Infected', 'Buddy', 'SimpleNpc', 'Horse', 'Dog', 'Character',
              'NdGameObject', 'ProcessWeapon', 'ProcessPickup', 'Human', 'Runner', 'Clicker', 'Stalker', 'Bloater',
              'Shambler', 'RatKing', 'Militia', 'Scar', 'Rattler', 'NpcBase', 'Boat', 'DriveableVehicle']
TYPE_BY_SID = {fnv1a64(n): n for n in TYPE_NAMES}


def module_base(pid):
    psapi = C.WinDLL('psapi')
    h = k32.OpenProcess(0x410, False, pid)
    mods = (W.HMODULE * 1)()
    need = W.DWORD()
    psapi.EnumProcessModulesEx.argtypes = [W.HANDLE, C.POINTER(W.HMODULE), W.DWORD, C.POINTER(W.DWORD), W.DWORD]
    psapi.EnumProcessModulesEx(h, mods, C.sizeof(mods), C.byref(need), 3)
    return mods[0] or 0


class Game(Proc):
    def __init__(self):
        super().__init__(find_pid('tlou-ii.exe'))
        self.base = module_base(self.pid)

    def rva(self, a):
        return a - self.base if self.base <= a < self.base + 0x9A68000 else None

    def f32s(self, addr, n):
        b = self.read(addr, 4 * n)
        return None if b is None else struct.unpack('<%df' % n, b)

    def u32(self, addr):
        b = self.read(addr, 4)
        return None if b is None else struct.unpack('<I', b)[0]

    def cstr(self, addr, n=64):
        b = self.read(addr, n) if addr else None
        if not b:
            return ''
        e = b.find(b'\0')
        s = b[:e if e >= 0 else n]
        return s.decode('latin1') if all(32 <= c < 127 for c in s) else ''

    def describe(self, p):
        """Process 对象的一行描述：虚表、类型名哈希、名字、坐标。"""
        vt = self.u64(p)
        tsid = self.u64(p + 0x48)
        pos = self.f32s(p + 0x130, 4)
        name = ''
        for off in (0x18, 0x20, 0x28, 0x58, 0x60):
            q = self.u64(p + off)
            s = self.cstr(q) if q and q > 0x10000 else ''
            if len(s) >= 3:
                name += f' +{off:#x}="{s}"'
        vr = self.rva(vt) if vt else None
        return (f'{p:#x} vt=exe+{vr:#x} ' if vr is not None else f'{p:#x} vt={vt} ') + \
            f'type={TYPE_BY_SID.get(tsid, hex(tsid) if tsid else None)} id={self.u32(p + 0x94)} pos={pos}{name}'


def probe():
    g = Game()
    print(f'pid {g.pid} base {g.base:#x}')
    node = g.u64(g.base + RVA_PLAYER_HANDLE)
    pid_ = g.u32(g.base + RVA_PLAYER_ID)
    print(f'玩家句柄节点 {node and hex(node)} id {pid_}')
    if node:
        p = g.u64(node + 8)
        if p:
            ok = g.u32(p + 0x94) == pid_
            print('玩家:', g.describe(p), '句柄有效' if ok else '句柄 id 不符')
            print('  朝向四元数 +0x140:', g.f32s(p + 0x140, 4))
            print('  阵营 +0x200:', (g.read(p + 0x200, 1) or b'?')[0], ' 血量系统 +0x610:', hex(g.u64(p + 0x610) or 0),
                  ' 关节 +0x258:', hex(g.u64(p + 0x258) or 0))
    print('--- EngineComponents')
    for i in range(48):
        c = g.u64(g.base + RVA_COMPONENTS + i * 8)
        if not c:
            continue
        vt = g.u64(c)
        vr = g.rva(vt) if vt else None
        print(f'  [{i}] {c:#x}' + (f' vt=exe+{vr:#x}' if vr is not None else ''))
    print('--- 渲染相机')
    for i in range(3):
        a = g.base + RVA_RENDER_CAMERAS + i * CAM_STRIDE
        f = g.f32s(a, CAM_STRIDE // 4)
        if not f:
            continue
        print(f'  相机 {i} @exe+{RVA_RENDER_CAMERAS + i * CAM_STRIDE:#x}')
        for row in range(0, 0x140, 0x10):
            v = f[row // 4: row // 4 + 4]
            print(f'    +{row:#05x}: ' + ' '.join(f'{x:12.5f}' if abs(x) < 1e7 and (abs(x) > 1e-6 or x == 0) else f'{x:12.3e}' for x in v))


def npc_manager(g):
    return g.u64(g.base + RVA_COMPONENTS + 16 * 8)


def iter_npcs(g):
    """NpcManager（组件 16）：+0x08 元素基址，+0x18 占用位图，+0x20 位数，+0x40 元素步长；
    元素 +0x08 句柄节点、+0x10 进程 id；Process* = [节点+8]，要求 Process+0x94 == id。"""
    mgr = npc_manager(g)
    if not mgr:
        return
    base, bits, end, stride = g.u64(mgr + 8), g.u64(mgr + 0x18), g.u32(mgr + 0x20), g.u64(mgr + 0x40)
    if not base or not bits or not end or end > 4096 or not stride or stride > 0x1000:
        return
    raw = g.read(bits, (end + 63) // 64 * 8) or b''
    for idx in range(end):
        if idx // 8 >= len(raw) or not (raw[idx // 8] >> (idx % 8)) & 1:
            continue
        el = base + idx * stride
        node, pid_ = g.u64(el + 8), g.u32(el + 0x10)
        if not node or not pid_:
            continue
        p = g.u64(node + 8)
        if p and g.u32(p + 0x94) == pid_:
            yield idx, p


def npcs():
    g = Game()
    mgr = npc_manager(g)
    print(f'NpcManager {mgr:#x}: 基址 {g.u64(mgr + 8):#x} 位图 {g.u64(mgr + 0x18):#x} 位数 {g.u32(mgr + 0x20)} 步长 {g.u64(mgr + 0x40):#x}')
    node = g.u64(g.base + RVA_PLAYER_HANDLE)
    me = g.u64(node + 8) if node else 0
    mypos = g.f32s(me + 0x130, 3) if me else None
    n = 0
    for idx, p in iter_npcs(g):
        n += 1
        pos = g.f32s(p + 0x130, 3)
        dist = sum((a - b) ** 2 for a, b in zip(pos, mypos)) ** 0.5 if mypos and pos else -1
        hs = g.u64(p + 0x610) or 0
        hvt = g.u64(hs) if hs else 0
        hraw = g.read(hs, 0x40) if hs else None
        print(f'#{idx} {g.describe(p)}')
        print(f'    距离 {dist:.1f} m 阵营 {(g.read(p + 0x200, 1) or b"?")[0]} userId={g.u64(p + 0xB0):#x} +0xC0={g.u64(p + 0xC0):#x} '
              f'血量系统 vt=exe+{(g.rva(hvt) or 0):#x} 关节={g.u64(p + 0x258) or 0:#x}')
        if hraw:
            print('    血量系统前 0x40: ' + ' '.join(f'{x:08x}' for x in struct.unpack('<16I', hraw)))
    print(f'共 {n} 个 NPC')


def view_proj(g, cam=0):
    """视图(+0x50) x 投影(+0x90)，行向量约定 clip = [x y z 1] * M。
    投影第 3 行前两项是抗锯齿的亚像素抖动（每帧变，±1.5 像素），清零后再乘；+0xD0 那份现成的带着抖动，不用。"""
    a = g.base + RVA_RENDER_CAMERAS + cam * CAM_STRIDE
    v, p = g.f32s(a + 0x50, 16), list(g.f32s(a + 0x90, 16))
    p[8] = p[9] = 0.0
    return [sum(v[r * 4 + k] * p[k * 4 + c] for k in range(4)) for r in range(4) for c in range(4)]


def w2s(m, p, w, h):
    x, y, z = p[0], p[1], p[2]
    cx = x * m[0] + y * m[4] + z * m[8] + m[12]
    cy = x * m[1] + y * m[5] + z * m[9] + m[13]
    cw = x * m[3] + y * m[7] + z * m[11] + m[15]
    if cw < 0.05:
        return None
    return (cx / cw * 0.5 + 0.5) * w, (0.5 - cy / cw * 0.5) * h


def joints(g, p):
    """Process+0x1C0 = FgAnimData；+0x28 骨架（+0x48 关节数，+0x68 名字哈希数组）；
    +0x40 关节缓存（+0x60 世界坐标有效位图，+0xA8 世界定位数组，每个 0x20 = 位置 xyzw + 四元数）。"""
    a = g.u64(p + 0x1C0)
    if not a:
        return None
    skel = g.u64(a + 0x28)
    n = g.u32(skel + 0x48) if skel else 0
    names_p = g.u64(skel + 0x68) if skel else 0
    jc = a + 0x40
    locs_p, bits_p = g.u64(jc + 0xA8), g.u64(jc + 0x60)
    if not n or n > 4000 or not names_p or not locs_p:
        return {'n': n, 'skel': skel, 'names_p': names_p, 'locs_p': locs_p}
    nraw = g.read(names_p, 16 * n) or b'\0' * 16 * n
    names = [struct.unpack_from('<Q', nraw, i * 16)[0] for i in range(n)]       # 名字哈希
    name_ptrs = [struct.unpack_from('<Q', nraw, i * 16 + 8)[0] for i in range(n)]  # const char*
    raw = g.read(locs_p, 0x20 * n)
    bits = g.read(bits_p, (n + 63) // 64 * 8) if bits_p else None
    locs, valid = [], []
    for i in range(n):
        locs.append(struct.unpack_from('<8f', raw, i * 0x20) if raw else None)
        valid.append(bool(bits and (bits[i // 8] >> (i % 8)) & 1))
    return {'n': n, 'names': names, 'name_ptrs': name_ptrs, 'locs': locs, 'valid': valid}


def health(g, p):
    """Character+0x610 = 血量系统；+0x40 当前血量（int），上限 = +0x4C + +0x50 + +0x54。死亡 = 当前血量 <= 0（游戏自己的判定）。"""
    hs = g.u64(p + 0x610)
    b = g.read(hs, 0x58) if hs else None
    if not b:
        return None, None
    cur, a, b_, c = struct.unpack_from('<i', b, 0x40)[0], *struct.unpack_from('<3i', b, 0x4C)
    return cur, a + b_ + c


def joint_index(g, j, name):
    sid = fnv1a64(name)
    return j['names'].index(sid) if sid in j['names'] else -1


def verify(shot='logs/shot_raw.png', out='logs/verify_w2s.jpg'):
    """把读到的 NPC 位置 / 关节 / 血量画到刚截的游戏画面上，人眼核对投影对不对。"""
    from PIL import Image, ImageDraw, ImageFont
    g = Game()
    im = Image.open(shot).convert('RGB')
    w, h = im.size
    d = ImageDraw.Draw(im)
    try:
        font = ImageFont.truetype('C:/Windows/Fonts/msyh.ttc', 30)
    except OSError:
        font = ImageFont.load_default()
    m = view_proj(g)
    node = g.u64(g.base + RVA_PLAYER_HANDLE)
    me = g.u64(node + 8) if node else 0
    mypos = g.f32s(me + 0x130, 3)
    print(f'赴死之旅: is-rogue-mode={(g.read(g.base + 0x4169F98, 1) or b"?")[0]} overall-mode={g.u32(g.base + 0x4162D70)} daily-seed={g.u32(g.base + 0x4162D64)}')
    for idx, p in iter_npcs(g):
        pos = g.f32s(p + 0x130, 3)
        cur, mx = health(g, p)
        dead = cur is not None and cur <= 0
        dist = sum((a - b) ** 2 for a, b in zip(pos, mypos)) ** 0.5
        fac = (g.read(p + 0x200, 1) or b'?')[0]
        col = (150, 150, 150) if dead else (255, 70, 70)
        j = joints(g, p)
        head = None
        if j and 'locs' in j:
            for i, loc in enumerate(j['locs']):
                if loc and j['valid'][i] and max(abs(loc[k] - pos[k]) for k in range(3)) < 3:
                    sj = w2s(m, loc, w, h)
                    if sj:
                        d.ellipse([sj[0] - 2, sj[1] - 2, sj[0] + 2, sj[1] + 2], fill=(0, 230, 0) if not dead else (110, 110, 110))
            hi = joint_index(g, j, 'headb')
            if hi >= 0 and j['valid'][hi]:
                head = j['locs'][hi][:3]
        s = w2s(m, head or pos, w, h)
        print(f'npc{idx}: 类型阵营={fac} 血量={cur}/{mx} {"已死" if dead else "活着"} 距离={dist:.1f}m 脚底={tuple(round(x, 2) for x in pos)} '
              f'头(headb)={head and tuple(round(x, 2) for x in head)} 屏幕={s and tuple(round(x) for x in s)}')
        if s:
            r = max(10, int(300 / max(dist, 1)))
            d.rectangle([s[0] - r, s[1] - r, s[0] + r, s[1] + r], outline=col, width=4)
            d.text((s[0] + r + 8, s[1] - 20), f'{"尸体" if dead else "感染者"} {cur}/{mx}  {dist:.0f}m', fill=col, font=font)
    im.resize((w // 2, h // 2)).save(out, quality=88)
    print('->', out)


def jointdump():
    """列出玩家和每个 NPC 的关节名（骨架里自带明文名字）和离脚底的高度。"""
    g = Game()
    node = g.u64(g.base + RVA_PLAYER_HANDLE)
    me = g.u64(node + 8) if node else 0
    for label, p in [('player', me)] + [(f'npc{idx}', q) for idx, q in iter_npcs(g)]:
        pos = g.f32s(p + 0x130, 3)
        j = joints(g, p)
        if not j or 'locs' not in j:
            continue
        nm = [g.cstr(q, 48) or hex(j['names'][i]) for i, q in enumerate(j['name_ptrs'])]
        ok = sum(1 for i, s in enumerate(nm) if not s.startswith('0x') and fnv1a64(s) == j['names'][i])
        rows = [(loc[1] - pos[1], i, nm[i]) for i, loc in enumerate(j['locs']) if loc]
        print(f'== {label}: {j["n"]} 个关节，明文名字和哈希对得上的 {ok} 个')
        print('   前 30 个: ' + ', '.join(f'{i}:{s}' for i, s in enumerate(nm[:30])))
        print('   最高的 12 个: ' + ', '.join(f'{i}:{s}({h_:+.2f})' for h_, i, s in sorted(rows, reverse=True)[:12]))
        hits = [(i, s, h_) for h_, i, s in rows if any(k in s.lower() for k in ('head', 'eye', 'jaw', 'neck', 'targ', 'spined', 'pelvis'))]
        print('   head/eye/jaw/neck/targ/spined/pelvis: ' + ', '.join(f'{i}:{s}({h_:+.2f})' for i, s, h_ in hits[:24]))
        hs = g.u64(p + 0x610)
        if hs:
            b = g.read(hs, 0x60)
            print(f'   血量系统 {hs:#x}: +0x38={struct.unpack_from("<f", b, 0x38)[0]:.3f} +0x3C={struct.unpack_from("<f", b, 0x3C)[0]:.3f} '
                  f'+0x40(当前血量)={struct.unpack_from("<i", b, 0x40)[0]} +0x44={struct.unpack_from("<i", b, 0x44)[0]} +0x48={struct.unpack_from("<i", b, 0x48)[0]} +0x4C={struct.unpack_from("<i", b, 0x4C)[0]}')
            print('   血量系统 0x00-0x60: ' + ' '.join(f'{x:08x}' for x in struct.unpack('<24I', b)))


def watch(seconds=3.0, hz=30):
    """游戏在动的时候采样：关节世界坐标有效位是不是一直亮、对象指针会不会变、头在不在动。"""
    import time
    g = Game()
    stats = {}
    t_end = time.time() + seconds
    n_samples = 0
    while time.time() < t_end:
        n_samples += 1
        for idx, p in iter_npcs(g):
            a = g.u64(p + 0x1C0)
            skel = g.u64(a + 0x28) if a else 0
            n = g.u32(skel + 0x48) if skel else 0
            bits_p = g.u64(a + 0x40 + 0x60) if a else 0
            locs_p = g.u64(a + 0x40 + 0xA8) if a else 0
            bits = g.read(bits_p, (n + 63) // 64 * 8) if bits_p and 0 < n < 4000 else None
            valid = sum(bin(x).count('1') for x in bits) if bits else -1
            head = g.f32s(locs_p + 7 * 0x20, 3) if locs_p else None
            hbit = bool(bits and (bits[0] >> 7) & 1)
            s = stats.setdefault(g.u32(p + 0x94), {'idx': idx, 'ptrs': set(), 'minvalid': 10**9, 'n': n, 'heads': [], 'hbit0': 0, 'type': TYPE_BY_SID.get(g.u64(p + 0x48), hex(g.u64(p + 0x48) or 0)),
                                                   'fac': (g.read(p + 0x200, 1) or b'?')[0]})
            s['ptrs'].add(p)
            s['minvalid'] = min(s['minvalid'], valid)
            s['hbit0'] += 0 if hbit else 1
            if head:
                s['heads'].append(head)
            s['hp'] = health(g, p)
        time.sleep(1.0 / hz)
    print(f'采样 {n_samples} 次, {seconds} 秒')
    for pid_, s in stats.items():
        hs = s['heads']
        moved = max((sum((a - b) ** 2 for a, b in zip(hs[0], h_)) ** 0.5 for h_ in hs), default=0) if hs else -1
        print(f'  npc#{s["idx"]} id={pid_} 类型={s["type"]} 阵营={s["fac"]} 血量={s["hp"]} 关节={s["n"]} 最少有效={s["minvalid"]} 头部有效位掉过 {s["hbit0"]} 次 '
              f'指针换过 {len(s["ptrs"])} 个 头移动了 {moved:.2f} m')


def attach():
    """列出玩家和每个 NPC 的挂点名。挂点系统 = [对象+0x1F0]：+0x04 个数，+0x08 数组（每项 0x40，名字哈希在 +0x20）。"""
    from t2r import Exe
    names = Exe().word_dict()
    g = Game()
    node = g.u64(g.base + RVA_PLAYER_HANDLE)
    me = g.u64(node + 8) if node else 0
    for label, p in [('player', me)] + [(f'npc{idx}', q) for idx, q in iter_npcs(g)]:
        a = g.u64(p + 0x1F0)
        if not a:
            print(label, '没有挂点系统')
            continue
        n, arr = g.u32(a + 4), g.u64(a + 8)
        if not n or n > 512 or not arr:
            print(label, '挂点表读不到', n, arr)
            continue
        raw = g.read(arr, n * 0x40)
        sids = [struct.unpack_from('<Q', raw, i * 0x40 + 0x20)[0] for i in range(n)]
        nm = [names.get(s, hex(s)) for s in sids]
        print(f'{label}: 句柄节点 [对象+0x80]={g.u64(p + 0x80):#x} id={g.u32(p + 0x94)}  挂点 {n} 个: ' + ', '.join(nm))


def wait_motion(timeout=200.0):
    """等游戏动起来（相机位置 / 朝向在变），最多等 timeout 秒。打印 moving 或 timeout。"""
    import time
    g = Game()
    t_end = time.time() + float(timeout)
    prev, hits = None, 0
    while time.time() < t_end:
        cur = g.f32s(g.base + RVA_RENDER_CAMERAS + 0x10, 16)
        if prev and cur and max(abs(a - b) for a, b in zip(prev, cur)) > 1e-4:
            hits += 1
            if hits >= 5:
                print('moving')
                return
        prev = cur
        time.sleep(0.2)
    print('timeout')


def camjitter(seconds=2.0):
    """相机数据的逐帧抖动：哪些浮点在变、同一个世界点用各个矩阵投影出来晃多少像素。暂停时跑最清楚。"""
    import time
    g = Game()
    a = g.base + RVA_RENDER_CAMERAS
    n_f = 0x150 // 4
    samples = []
    t_end = time.time() + float(seconds)
    while time.time() < t_end:
        f = g.f32s(a, n_f)
        if f:
            samples.append(f)
        time.sleep(0.002)
    print(f'采样 {len(samples)} 次')
    lo = [min(s[i] for s in samples) for i in range(n_f)]
    hi = [max(s[i] for s in samples) for i in range(n_f)]
    changed = [(i * 4, lo[i], hi[i]) for i in range(n_f) if hi[i] - lo[i] > 0]
    print('在变的浮点（偏移: 最小 ~ 最大）:')
    for off, l_, h_ in changed:
        print(f'  +{off:#05x}: {l_:.7f} ~ {h_:.7f}  (幅度 {h_ - l_:.2e})')
    # 找一个世界点：第一个 NPC 的脚底
    pt = None
    for idx, p in iter_npcs(g):
        pt = g.f32s(p + 0x130, 3)
        break
    if not pt:
        pt = g.f32s(a + 0x40, 3)
    W, H = 2560, 1440

    def proj(m, p):
        cx = p[0] * m[0] + p[1] * m[4] + p[2] * m[8] + m[12]
        cy = p[0] * m[1] + p[1] * m[5] + p[2] * m[9] + m[13]
        cw = p[0] * m[3] + p[1] * m[7] + p[2] * m[11] + m[15]
        return ((cx / cw * 0.5 + 0.5) * W, (0.5 - cy / cw * 0.5) * H) if abs(cw) > 1e-6 else (0, 0)

    def mul(a_, b_):
        return [sum(a_[r * 4 + k] * b_[k * 4 + c] for k in range(4)) for r in range(4) for c in range(4)]

    def spread(pts):
        xs, ys = [p_[0] for p_ in pts], [p_[1] for p_ in pts]
        return f'x 晃 {max(xs) - min(xs):.3f} 像素, y 晃 {max(ys) - min(ys):.3f} 像素, 中心 ({sum(xs) / len(xs):.1f}, {sum(ys) / len(ys):.1f})'

    def mat(s, off):
        return list(s[off // 4: off // 4 + 16])

    cands = {
        '+0xD0 视图投影（现在用的）': lambda s: mat(s, 0xD0),
        '+0x110 另一份视图投影': lambda s: mat(s, 0x110),
        '视图(+0x50) x 投影(+0x90)': lambda s: mul(mat(s, 0x50), mat(s, 0x90)),
    }

    def nojit(s):
        pr = mat(s, 0x90)
        pr[8] = 0.0
        pr[9] = 0.0
        return mul(mat(s, 0x50), pr)
    cands['视图 x 投影（把投影第 3 行前两项清零）'] = nojit
    for name, fn in cands.items():
        print(f'  {name}: ' + spread([proj(fn(s), pt) for s in samples]))


if __name__ == '__main__':
    {'probe': probe, 'npcs': npcs, 'verify': verify, 'jointdump': jointdump, 'watch': watch, 'wait_motion': wait_motion, 'camjitter': camjitter, 'attach': attach}[sys.argv[1] if len(sys.argv) > 1 else 'probe'](*sys.argv[2:])
