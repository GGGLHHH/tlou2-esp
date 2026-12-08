"""t2r: tlou-ii.exe 静态分析公共库。只读磁盘上的可执行文件，不碰游戏进程。

RVA 都相对模块基址（磁盘镜像基址 0x140000000）。
"""
import bisect
import re
import struct

IMAGE_BASE = 0x140000000
def default_exe():
    """游戏 exe 在哪：环境变量 TLOU2_EXE，或者 tools/exe_path.txt 里写一行完整路径（这个文件不进版本库）。"""
    import os
    p = os.environ.get('TLOU2_EXE')
    if p:
        return p
    f = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'exe_path.txt')
    if os.path.exists(f):
        return open(f, encoding='utf-8').read().strip()
    raise SystemExit('找不到游戏 exe：设置环境变量 TLOU2_EXE，或者在 tools/exe_path.txt 里写上 tlou-ii.exe 的完整路径')


def fnv1a64(s):
    """引擎的 StringId64：FNV-1a 64。"""
    if isinstance(s, str):
        s = s.encode()
    h = 0xCBF29CE484222325
    for b in s:
        h ^= b
        h = (h * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return h


class Exe:
    def __init__(self, path=None):
        path = path or default_exe()
        self.path = path
        self.d = open(path, 'rb').read()
        d = self.d
        pe = struct.unpack_from('<I', d, 0x3C)[0]
        nsec = struct.unpack_from('<H', d, pe + 6)[0]
        self.timestamp = struct.unpack_from('<I', d, pe + 8)[0]
        optsz = struct.unpack_from('<H', d, pe + 20)[0]
        opt = pe + 24
        self.dirs = [struct.unpack_from('<II', d, opt + 112 + i * 8) for i in range(16)]
        self.secs = {}
        self.sec_list = []
        so = opt + optsz
        for i in range(nsec):
            name = d[so:so + 8].rstrip(b'\0').decode('latin1')
            vsize, va, rawsize, rawptr = struct.unpack_from('<IIII', d, so + 8)
            self.secs[name] = (va, vsize, rawptr, rawsize)
            self.sec_list.append((name, va, vsize, rawptr, rawsize))
            so += 40
        tva, tvs, tra, trs = self.secs['.text']
        self.text_rva = tva
        self.text = d[tra:tra + min(tvs, trs)]
        # .pdata：函数起点表
        ex_rva, ex_sz = self.dirs[3]
        o = self.rva2off(ex_rva)
        n = ex_sz // 12
        raw = struct.unpack_from('<%dI' % (n * 3), d, o)
        self.funcs = sorted((raw[i * 3], raw[i * 3 + 1], raw[i * 3 + 2]) for i in range(n) if raw[i * 3])
        self.func_begins = [f[0] for f in self.funcs]

    # ---- 地址换算 ----
    def rva2off(self, rva):
        for name, va, vsize, rawptr, rawsize in self.sec_list:
            if va <= rva < va + max(vsize, rawsize):
                dlt = rva - va
                return rawptr + dlt if dlt < rawsize else None
        return None

    def off2rva(self, off):
        for name, va, vsize, rawptr, rawsize in self.sec_list:
            if rawptr <= off < rawptr + rawsize:
                return va + off - rawptr
        return None

    def sec_of(self, rva):
        for name, va, vsize, rawptr, rawsize in self.sec_list:
            if va <= rva < va + max(vsize, rawsize):
                return name
        return None

    def bytes(self, rva, n):
        o = self.rva2off(rva)
        return b'' if o is None else self.d[o:o + n]

    def u32(self, rva):
        return struct.unpack('<I', self.bytes(rva, 4))[0]

    def i32(self, rva):
        return struct.unpack('<i', self.bytes(rva, 4))[0]

    def u64(self, rva):
        return struct.unpack('<Q', self.bytes(rva, 8))[0]

    def cstr(self, rva, maxlen=300):
        b = self.bytes(rva, maxlen)
        e = b.find(b'\0')
        return b[:e].decode('latin1') if e >= 0 else b.decode('latin1')

    # ---- 查找 ----
    @staticmethod
    def _rx(pattern):
        return re.compile(b''.join(b'.' if t in ('?', '??') else re.escape(bytes([int(t, 16)]))
                                   for t in pattern.split()), re.S)

    def find(self, pattern, limit=50):
        """IDA 风格特征码，在 .text 里找，返回 RVA 列表。"""
        out = []
        for m in self._rx(pattern).finditer(self.text):
            out.append(self.text_rva + m.start())
            if len(out) >= limit:
                break
        return out

    def rip(self, instr_rva, disp_off, instr_len):
        return instr_rva + instr_len + self.i32(instr_rva + disp_off)

    def func_start(self, rva):
        """含这个地址的函数起点（按 .pdata；链式展开信息会落在片段起点上）。"""
        i = bisect.bisect_right(self.func_begins, rva) - 1
        if i < 0:
            return None
        b, e, _ = self.funcs[i]
        return b if b <= rva < e else None

    def func_end(self, rva):
        i = bisect.bisect_right(self.func_begins, rva) - 1
        return self.funcs[i][1] if i >= 0 else None

    def find_str(self, text, exact=True):
        """.rdata 里的字符串，返回 RVA 列表。"""
        va, vsize, rawptr, rawsize = self.secs['.rdata']
        blob = self.d[rawptr:rawptr + rawsize]
        needle = text.encode() + (b'\0' if exact else b'')
        out, i = [], blob.find(needle)
        while i >= 0:
            if not exact or i == 0 or blob[i - 1] == 0:
                out.append(va + i)
            i = blob.find(needle, i + 1)
        return out

    def lea_xrefs(self, target_rva, limit=200):
        """.text 里所有 rip 相对寻址到 target 的 lea/mov（48/4C 8D|8B modrm=rip）。"""
        out = []
        t = self.text
        for m in re.finditer(rb'[\x48\x4C][\x8D\x8B][\x05\x0D\x15\x1D\x25\x2D\x35\x3D]', t):
            k = m.start()
            if self.text_rva + k + 7 + struct.unpack_from('<i', t, k + 3)[0] == target_rva:
                out.append(self.text_rva + k)
                if len(out) >= limit:
                    break
        return out

    # ---- 脚本原生函数表 ----
    def natives(self):
        """返回 {sid: (obj_rva, func_rva)}。

        注册处：lea rax,[obj]; mov r8,<sid>; ... call Register
        obj 初始化：lea rdx,[func]; lea rcx,[obj]; jmp ctor
        """
        t, tv = self.text, self.text_rva
        init = {}
        for m in re.finditer(rb'\x48\x8D\x15(....)\x48\x8D\x0D(....)\xE9', t, re.S):
            k = m.start()
            f = tv + k + 7 + struct.unpack('<i', m.group(1))[0]
            obj = tv + k + 14 + struct.unpack('<i', m.group(2))[0]
            init[obj] = f
        out = {}
        for m in re.finditer(rb'\x49\xB8(........)', t, re.S):
            i = m.start()
            j = t.rfind(b'\x48\x8D\x05', max(0, i - 16), i)
            if j < 0:
                continue
            obj = tv + j + 7 + struct.unpack_from('<i', t, j + 3)[0]
            if obj in init:
                out[struct.unpack('<Q', m.group(1))[0]] = (obj, init[obj])
        return out

    def word_dict(self, extra_files=()):
        """把文件里所有像符号名的词都哈希一遍，用来把 sid 反查成名字。"""
        names = {}
        word = re.compile(rb'[a-zA-Z*][a-zA-Z0-9\-?!*></=+.]{2,90}')
        blobs = [self.d] + [open(f, 'rb').read() for f in extra_files]
        for blob in blobs:
            for m in word.finditer(blob):
                w = m.group()
                for cand in {w, w.rstrip(b'-'), w.rstrip(b'.'), w.lower()}:
                    names.setdefault(fnv1a64(cand), cand.decode('latin1'))
        return names