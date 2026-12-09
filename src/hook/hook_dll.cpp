// tlou2_hook.dll：注入到游戏里，让魔法子弹在游戏自己的线程上改子弹方向。
//
// 为什么要注入：以前浮窗从外面往武器对象 +0xF30 / +0xF40 写「下一发初速度」，但引擎会整理堆、对象会搬家，
// 「读句柄 → 核对 id → 写」之间对象被挪走时，这 17 个字节就写进了别的对象。2026-12-09 实机崩过一次
// （别的 Process 的虚表指针被写成了速度向量，见 docs/findings.md 第 12 节）。
//
// 做法：ProcessWeapon 的虚表槽 +0xC50（0x117E2A0）是开火时算这一发起点和方向的函数，0x118CEF0 每发调一次，
// 第 5 个参数指向调用方栈上的 {float 速度[4], byte 有没有}。我们把这个槽换成自己的函数：是玩家当前那把枪、浮窗又给了目标，
// 就把栈上这一份填好再调原函数。只改栈上的局部变量，不碰任何会搬家的对象。
//
// 卸载：置位事件 Local\tlou2_hook_unload。先把槽换回原函数，确认没有线程还在我们的函数里，才卸。
#include <windows.h>

#include <share.h>

#include <atomic>
#include <initializer_list>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "magic_ipc.h"

namespace {

constexpr uint32_t kPeStamp = 0x687DF976;          // v1.6.10721.0105
constexpr uintptr_t kShotDirFnRva = 0x117E2A0;     // ProcessWeapon 虚表 +0xC50：算这一发的起点和方向
constexpr uintptr_t kWeaponVtableRva = 0x2DB01A8;  // ProcessWeapon 的虚表（只用来核对）
constexpr size_t kSlotShotDir = 0xC50;
constexpr size_t kProcId = 0x94;
constexpr int kMaxSlots = 32;

using ShotDirFn = uintptr_t (*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t);

HMODULE g_self = nullptr;
uintptr_t g_base = 0;
FILE* g_log = nullptr;
long long g_logBytes = 0;
double g_qpcInv = 0;
LARGE_INTEGER g_t0{};
ShotDirFn g_orig = nullptr;
uintptr_t* g_slots[kMaxSlots]{};
int g_slotCount = 0;
magicipc::Shared* g_sh = nullptr;
std::atomic<int> g_inHook{ 0 };
std::atomic<int> g_faults{ 0 };
std::atomic<long long> g_applied{ 0 };

double NowMs()
{
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return static_cast<double>(c.QuadPart - g_t0.QuadPart) * 1000.0 * g_qpcInv;
}

void Log(const char* fmt, ...)
{
    if (!g_log || g_logBytes > 16ll * 1024 * 1024)
        return;
    char buf[512];
    int n = snprintf(buf, sizeof(buf), "[%10.1f] ", NowMs());
    va_list ap;
    va_start(ap, fmt);
    n += vsnprintf(buf + n, sizeof(buf) - static_cast<size_t>(n) - 2, fmt, ap);
    va_end(ap);
    if (n > static_cast<int>(sizeof(buf)) - 2)
        n = static_cast<int>(sizeof(buf)) - 2;
    buf[n++] = '\n';
    fwrite(buf, 1, static_cast<size_t>(n), g_log);
    fflush(g_log);
    g_logBytes += n;
}

bool Ptr(uintptr_t a) { return a >= 0x10000 && a <= 0x7FFFFFFFFFFFull; }

template <typename T>
T Rd(uintptr_t a) { return *reinterpret_cast<const T*>(a); }

// 开枪那一刻：是浮窗指定的那把枪就把栈上的「这一发初速度」填好。返回 true = 改了
bool Apply(uintptr_t weapon, uintptr_t start, uintptr_t ovr, float* aim)
{
    magicipc::Request r;
    if (!g_sh || !magicipc::ReadRequest(g_sh, r) || !r.weaponId || !Ptr(weapon) || !Ptr(start) || !Ptr(ovr))
        return false;
    if (Rd<uint32_t>(weapon + kProcId) != r.weaponId)
        return false;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    const double age = static_cast<double>(now.QuadPart - r.heartbeatQpc) * g_qpcInv;
    if (age > 0.3 || age < -0.05 || !(r.speed >= 20.0f && r.speed <= 5000.0f))
        return false;
    // 目标点外推到现在；有飞行时间的再加上飞行时间（迭代两次，距离跟着预判点变）
    double lead = static_cast<double>(now.QuadPart - r.sampleQpc) * g_qpcInv;
    lead = lead < 0 ? 0 : (lead > 0.1 ? 0.1 : lead);
    const float* o = reinterpret_cast<const float*>(start);
    float dx = 0, dy = 0, dz = 0;
    double flight = 0;
    for (int it = 0; it < 3; ++it) {
        const double t = lead + flight;
        dx = static_cast<float>(r.target[0] + r.vel[0] * t) - o[0];
        dy = static_cast<float>(r.target[1] + r.vel[1] * t) - o[1];
        dz = static_cast<float>(r.target[2] + r.vel[2] * t) - o[2];
        if (r.maxFlight <= 0)
            break;
        flight = std::sqrt(dx * dx + dy * dy + dz * dz) / r.speed;
        if (flight > r.maxFlight)
            flight = r.maxFlight;
    }
    const float len = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (!(len >= 0.2f && len < 1000.0f))
        return false;
    aim[0] = o[0] + dx;
    aim[1] = o[1] + dy;
    aim[2] = o[2] + dz;
    const float k = r.speed / len;
    float* v = reinterpret_cast<float*>(ovr);
    v[0] = dx * k;
    v[1] = dy * k;
    v[2] = dz * k;
    v[3] = 0.0f;
    *reinterpret_cast<uint8_t*>(ovr + 0x10) = 1;
    g_sh->lastShotTrack = r.trackId;
    g_sh->lastShotQpc = now.QuadPart;
    return true;
}

int ApplyGuarded(uintptr_t weapon, uintptr_t start, uintptr_t ovr, float* aim)
{
    __try {
        return Apply(weapon, start, ovr, aim) ? 1 : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

// 原函数算完以后：起点可能被换成了枪口（实测离相机算的那条线平行偏开 15～40 厘米）。
// 2026-12-09 第一版按枪口起点重算方向，方向对了，但枪口比镜头低、偏右，从枪口到头那条线会被镜头看不出来的栏杆、箱子边挡住
// （实测 14 米外、全程「看得见」的目标 8 发全没掉血）。所以把起点也挪回「镜头 → 瞄点」这条线上：
// 深度取原函数给的起点投影到这条线上的位置（和枪口差不多远），方向直指瞄点。镜头看得见目标，这条线就过得去。
// 覆盖起点（a6）和两份输出方向（a7 不带散布、a8 带散布，生成子弹用 a6 + a8）
void Correct(const float* from, uintptr_t finalStart, uintptr_t dirA, uintptr_t dirB, const float* aim)
{
    __try {
        if (!Ptr(finalStart) || !Ptr(dirB))
            return;
        const float dx = aim[0] - from[0], dy = aim[1] - from[1], dz = aim[2] - from[2];
        const float len = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (!(len >= 0.2f && len < 1000.0f))
            return;
        const float d[3] = { dx / len, dy / len, dz / len };
        float* s = reinterpret_cast<float*>(finalStart);
        float t = (s[0] - from[0]) * d[0] + (s[1] - from[1]) * d[1] + (s[2] - from[2]) * d[2];
        if (t < 0.0f)
            t = 0.0f;
        if (t > len - 0.1f)
            t = len - 0.1f;
        s[0] = from[0] + d[0] * t;
        s[1] = from[1] + d[1] * t;
        s[2] = from[2] + d[2] * t;
        for (uintptr_t p : { dirA, dirB }) {
            if (!Ptr(p))
                continue;
            float* o = reinterpret_cast<float*>(p);
            o[0] = d[0];
            o[1] = d[1];
            o[2] = d[2];
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

// 把游戏最后实际用的起点和方向记下来，浮窗拿去核对弹道
void Record(const float* start, uintptr_t finalStart, uintptr_t finalDir, const float* aim)
{
    __try {
        magicipc::Shared::Shot& s = g_sh->lastShot;
        s.qpc = g_sh->lastShotQpc;
        for (int i = 0; i < 3; ++i) {
            s.start[i] = start[i];
            s.finalStart[i] = Ptr(finalStart) ? reinterpret_cast<const float*>(finalStart)[i] : 0.0f;
            s.finalDir[i] = Ptr(finalDir) ? reinterpret_cast<const float*>(finalDir)[i] : 0.0f;
            s.aimPoint[i] = aim[i];
        }
        MemoryBarrier();
        InterlockedIncrement(&g_sh->lastShotSeq);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    InterlockedIncrement(&g_sh->shots);
}

uintptr_t HookShotDir(uintptr_t weapon, uintptr_t a2, uintptr_t a3, uintptr_t start, uintptr_t ovr, uintptr_t a6, uintptr_t a7, uintptr_t a8)
{
    ++g_inHook;
    float aim[3]{}, from[3]{};
    int r = 0;
    if (g_faults.load() < 8) {
        r = ApplyGuarded(weapon, start, ovr, aim);
        if (r > 0)
            std::memcpy(from, reinterpret_cast<const void*>(start), sizeof(from));
        if (r < 0) {
            const int f = ++g_faults;
            Log("改方向时出了异常（第 %d 次）%s", f, f >= 8 ? "，不再改了" : "");
        } else if (r > 0) {
            const long long n = ++g_applied;
            if (n <= 3 || n % 100 == 0)
                Log("改了第 %lld 发的方向", n);
        }
    }
    const uintptr_t ret = g_orig(weapon, a2, a3, start, ovr, a6, a7, a8);
    if (r > 0) {
        Correct(from, a6, a7, a8, aim);
        Record(from, a6, a8, aim);
    }
    --g_inHook;
    return ret;
}

// .rdata 里所有等于原函数地址的指针都换掉（ProcessWeapon 和它的子类的虚表都可能指着它）。
// 换的是同一个函数的入口，我们的函数原样转发，所以就算有不是虚表的引用也不会改变行为
bool Install()
{
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(g_base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(g_base + static_cast<uintptr_t>(dos->e_lfanew));
    const uintptr_t fn = g_base + kShotDirFnRva;
    if (Rd<uintptr_t>(g_base + kWeaponVtableRva + kSlotShotDir) != fn) {
        Log("ProcessWeapon 虚表 +0xC50 不是预期的函数，不挂");
        return false;
    }
    g_orig = reinterpret_cast<ShotDirFn>(fn);
    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++sec) {
        if (std::memcmp(sec->Name, ".rdata", 6) != 0)
            continue;
        uintptr_t* p = reinterpret_cast<uintptr_t*>(g_base + sec->VirtualAddress);
        const size_t n = sec->Misc.VirtualSize / 8;
        for (size_t k = 0; k < n && g_slotCount < kMaxSlots; ++k)
            if (p[k] == fn)
                g_slots[g_slotCount++] = &p[k];
    }
    int done = 0;
    for (int i = 0; i < g_slotCount; ++i) {
        DWORD old = 0;
        if (!VirtualProtect(g_slots[i], 8, PAGE_READWRITE, &old)) {
            g_slots[i] = nullptr;
            continue;
        }
        InterlockedCompareExchange64(reinterpret_cast<volatile LONG64*>(g_slots[i]), static_cast<LONG64>(reinterpret_cast<uintptr_t>(&HookShotDir)),
            static_cast<LONG64>(fn));
        VirtualProtect(g_slots[i], 8, old, &old);
        ++done;
    }
    Log("换了 %d 个指向 0x%llX 的槽", done, static_cast<unsigned long long>(kShotDirFnRva));
    return done > 0;
}

void Uninstall()
{
    const uintptr_t fn = g_base + kShotDirFnRva;
    for (int i = 0; i < g_slotCount; ++i) {
        if (!g_slots[i])
            continue;
        DWORD old = 0;
        if (!VirtualProtect(g_slots[i], 8, PAGE_READWRITE, &old))
            continue;
        InterlockedExchange64(reinterpret_cast<volatile LONG64*>(g_slots[i]), static_cast<LONG64>(fn));
        VirtualProtect(g_slots[i], 8, old, &old);
    }
}

DWORD WINAPI Main(void*)
{
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    g_qpcInv = 1.0 / static_cast<double>(f.QuadPart);
    QueryPerformanceCounter(&g_t0);
    HANDLE unload = CreateEventW(nullptr, TRUE, FALSE, magicipc::kUnloadEvent);
    if (!unload || GetLastError() == ERROR_ALREADY_EXISTS) { // 已经有一份在里面了：别去碰它
        if (unload)
            CloseHandle(unload);
        FreeLibraryAndExitThread(g_self, 0);
    }
    wchar_t path[MAX_PATH];
    GetModuleFileNameW(g_self, path, MAX_PATH);
    if (wchar_t* slash = wcsrchr(path, L'\\'))
        wcscpy_s(slash + 1, MAX_PATH - (slash + 1 - path), L"tlou2_hook.log");
    g_log = _wfsopen(path, L"w", _SH_DENYNO);

    HANDLE map = nullptr;
    bool ok = false;
    g_base = reinterpret_cast<uintptr_t>(GetModuleHandleW(L"tlou-ii.exe"));
    if (!g_base) {
        Log("这不是 tlou-ii.exe，不动");
    } else {
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(g_base);
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(g_base + static_cast<uintptr_t>(dos->e_lfanew));
        if (nt->FileHeader.TimeDateStamp != kPeStamp) {
            Log("游戏版本不对（时间戳 %08X，要 %08X），不挂", nt->FileHeader.TimeDateStamp, kPeStamp);
        } else {
            map = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(magicipc::Shared), magicipc::kMapName);
            if (map)
                g_sh = static_cast<magicipc::Shared*>(MapViewOfFile(map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(magicipc::Shared)));
            if (!g_sh) {
                Log("建不了共享内存（%lu），不挂", GetLastError());
            } else {
                std::memset(g_sh, 0, sizeof(*g_sh));
                g_sh->magic = magicipc::kMagic;
                g_sh->version = magicipc::kVersion;
                ok = Install();
                g_sh->patchedSlots = g_slotCount;
                if (ok)
                    InterlockedExchange(&g_sh->dllState, 1);
            }
        }
    }
    if (ok) {
        Log("挂好了，等浮窗给目标");
        WaitForSingleObject(unload, INFINITE);
        InterlockedExchange(&g_sh->dllState, 0);
        Uninstall();
        Sleep(300);
        for (int i = 0; i < 300 && g_inHook.load() != 0; ++i)
            Sleep(10);
    }
    const bool canFree = g_inHook.load() == 0;
    Log("摘掉了，累计改了 %lld 发，异常 %d 次%s", g_applied.load(), g_faults.load(), canFree ? "" : "；还有调用没返回，DLL 留在游戏里不卸");
    if (canFree) {
        if (g_sh)
            UnmapViewOfFile(g_sh);
        g_sh = nullptr;
        if (map)
            CloseHandle(map);
        if (g_log)
            fclose(g_log);
        g_log = nullptr;
    }
    CloseHandle(unload);
    if (canFree)
        FreeLibraryAndExitThread(g_self, 0);
    return 0;
}

} // namespace

BOOL APIENTRY DllMain(HMODULE mod, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = mod;
        DisableThreadLibraryCalls(mod);
        if (HANDLE t = CreateThread(nullptr, 0, Main, nullptr, 0, nullptr))
            CloseHandle(t);
    }
    return TRUE;
}
