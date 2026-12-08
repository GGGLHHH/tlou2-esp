"""tlmem: 外部只读内存工具（The Last of Us Part II 逆向用）。

只用 ReadProcessMemory，不写内存、不附加调试器。
"""
import ctypes as C
import ctypes.wintypes as W
import struct
import numpy as np

k32 = C.WinDLL('kernel32', use_last_error=True)
PROCESS_VM_READ = 0x10
PROCESS_QUERY_INFORMATION = 0x400
MEM_COMMIT = 0x1000
MEM_PRIVATE = 0x20000
MEM_IMAGE = 0x1000000
PAGE_READWRITE = 0x04
PAGE_WRITECOPY = 0x08
PAGE_GUARD = 0x100


class MBI(C.Structure):
    _fields_ = [('BaseAddress', C.c_uint64), ('AllocationBase', C.c_uint64),
                ('AllocationProtect', W.DWORD), ('PartitionId', W.WORD), ('_a', W.WORD),
                ('RegionSize', C.c_uint64), ('State', W.DWORD), ('Protect', W.DWORD),
                ('Type', W.DWORD), ('_b', W.DWORD)]


k32.OpenProcess.restype = W.HANDLE
k32.VirtualQueryEx.argtypes = [W.HANDLE, C.c_uint64, C.POINTER(MBI), C.c_size_t]
k32.VirtualQueryEx.restype = C.c_size_t
k32.ReadProcessMemory.argtypes = [W.HANDLE, C.c_uint64, C.c_void_p, C.c_size_t, C.POINTER(C.c_size_t)]
k32.ReadProcessMemory.restype = W.BOOL


def find_pid(name='tlou-ii.exe'):
    import subprocess
    out = subprocess.run(['tasklist', '/FI', f'IMAGENAME eq {name}', '/FO', 'CSV', '/NH'],
                         capture_output=True, text=True).stdout
    for line in out.splitlines():
        parts = [p.strip('"') for p in line.split('","')]
        if parts and parts[0].lower() == name.lower():
            return int(parts[1])
    raise SystemExit(f'{name} 没在运行')


class Proc:
    def __init__(self, pid=None):
        self.pid = pid or find_pid()
        self.h = k32.OpenProcess(PROCESS_VM_READ | PROCESS_QUERY_INFORMATION, False, self.pid)
        if not self.h:
            raise OSError(C.get_last_error())

    def regions(self, writable=True, max_size=1 << 31):
        addr = 0
        mbi = MBI()
        while k32.VirtualQueryEx(self.h, addr, C.byref(mbi), C.sizeof(mbi)):
            base, size = mbi.BaseAddress, mbi.RegionSize
            ok = mbi.State == MEM_COMMIT and not (mbi.Protect & PAGE_GUARD)
            if writable:
                ok = ok and (mbi.Protect & 0xFF) in (PAGE_READWRITE, PAGE_WRITECOPY)
            else:
                ok = ok and (mbi.Protect & 0xFF) not in (0, 0x01)
            if ok and size <= max_size:
                yield base, size, mbi.Type
            addr = base + size
            if addr >= 0x7FFFFFFFFFFF:
                break

    def read(self, addr, size):
        buf = C.create_string_buffer(size)
        n = C.c_size_t()
        if not k32.ReadProcessMemory(self.h, addr, buf, size, C.byref(n)):
            return None
        return buf.raw[:n.value]

    def read_f32(self, addr, n):
        b = self.read(addr, 4 * n)
        return None if b is None else np.frombuffer(b, '<f4')

    def u64(self, addr):
        b = self.read(addr, 8)
        return None if b is None else struct.unpack('<Q', b)[0]

    def chunks(self, writable=True, chunk=64 << 20):
        """逐块读取所有可读写区域，块之间重叠 64 字节以免漏掉跨块的矩阵。"""
        for base, size, typ in self.regions(writable):
            off = 0
            while off < size:
                n = min(chunk + 64, size - off)
                b = self.read(base + off, n)
                if b:
                    yield base + off, b, typ
                off += chunk


PROCESS_VM_WRITE = 0x20
PROCESS_VM_OPERATION = 0x8
k32.WriteProcessMemory.argtypes = [W.HANDLE, C.c_uint64, C.c_void_p, C.c_size_t, C.POINTER(C.c_size_t)]
k32.WriteProcessMemory.restype = W.BOOL


class WProc(Proc):
    """带写权限。只给验证 / 功能用，写前记原值。"""
    def __init__(self, pid=None):
        super().__init__(pid)
        self.hw = k32.OpenProcess(PROCESS_VM_WRITE | PROCESS_VM_OPERATION | PROCESS_VM_READ, False, self.pid)

    def write(self, addr, data):
        n = C.c_size_t()
        return bool(k32.WriteProcessMemory(self.hw, addr, data, len(data), C.byref(n)))

    def write_f32(self, addr, v):
        return self.write(addr, struct.pack('<f', v))
