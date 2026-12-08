"""resolve: 把参考实现（v1.0）里的特征码在本机版本上重新定位，输出全局变量 / 函数的 RVA。只读磁盘文件。"""
from t2r import Exe

e = Exe()
print(f'timestamp {e.timestamp:#x}')
P = {
    # 名字: (特征码, disp 偏移, 指令长度)  —— disp 偏移为 None 表示只要命中地址
    'player_handle (GetPlayer 里的 mov rcx,[PlayerHandle])': ('48 8B 44 24 20 48 85 C0 75 ?? 48 8B 0D ?? ?? ?? ?? 33 C0 48 85 C9 74 ?? 8B 15 ?? ?? ?? ?? 85 D2 74 ?? 48 8B 49 08', 13, 17),
    'player_id (同一处的 mov edx,[PlayerId])': ('48 8B 44 24 20 48 85 C0 75 ?? 48 8B 0D ?? ?? ?? ?? 33 C0 48 85 C9 74 ?? 8B 15 ?? ?? ?? ?? 85 D2 74 ?? 48 8B 49 08', 26, 30),
    'GetPlayer 函数头': ('48 83 EC 38 48 8B 05 ?? ?? ?? ?? 48 33 C4 48 89 44 24 28 E8 ?? ?? ?? ?? 84 C0 74 27 B9 0E 00 00 00 E8 ?? ?? ?? ?? 84 C0 74 19 48 8D 54 24 20 B9 0E 00 00 00 E8', None, 0),
    'EngineComponents 表 (return table[i])': ('8B C1 48 8D 0D ?? ?? ?? ?? 48 8B 04 C1 C3', 5, 9),
    'Event::Send': ('48 89 5C 24 10 48 89 74 24 18 57 48 81 EC 90 01 00 00 48 8B 05 ?? ?? ?? ?? 48 33 C4 48 89 84 24 80 01 00 00 C5 F8 10 02 48 8B F1 49 8B C0', None, 0),
    'task_graph_mgr': ('41 B0 01 44 89 A4 24 ?? ?? ?? ?? 48 8D 54 24 ?? 48 8D 0D ?? ?? ?? ?? E8', 19, 23),
}
for name, (pat, doff, ilen) in P.items():
    hits = e.find(pat, 8)
    if not hits:
        print(f'{name}: 没命中'); continue
    line = f'{name}: 命中 {len(hits)} 处, 第一处 {hits[0]:#x}'
    if doff is not None:
        line += ' -> ' + ', '.join(f'{e.rip(h, doff, ilen):#x}' for h in hits[:4])
    print(line)
for s in ('class Npc *__cdecl GetAnyBuddy(void)', 's_pCinematicMgr', 'Teleport Player'):
    for rva in e.find_str(s)[:2]:
        xr = e.lea_xrefs(rva, 4)
        print(f'字符串 "{s}" @ {rva:#x}: 引用 ' + ', '.join(f'{x:#x} (函数 {(e.func_start(x) or 0):#x})' for x in xr))
