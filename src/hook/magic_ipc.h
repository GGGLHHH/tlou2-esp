#pragma once
// 浮窗（tlou2_esp.exe）和注入进游戏的 tlou2_hook.dll 之间的共享内存。
// 共享内存由 DLL 在游戏进程里建；浮窗打开它，每帧写目标，DLL 在开枪那一刻读。
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdint>

namespace magicipc {

constexpr wchar_t kMapName[] = L"Local\\tlou2_magic_v1";
constexpr wchar_t kUnloadEvent[] = L"Local\\tlou2_hook_unload";
constexpr uint32_t kMagic = 0x54324D42;   // 'BM2T'
constexpr uint32_t kVersion = 4;

// 浮窗写：这一发要朝哪里打
struct Request {
    uint32_t weaponId = 0;   // 只改这把枪（Process id）；0 = 不改
    uint32_t trackId = 0;    // 目标的 Process id（只用来记账）
    float target[3]{};       // 目标点（世界坐标），采样时刻 sampleQpc
    float speed = 0;         // 这把枪原本的弹速：写进去的速度长度 = 弹速，命中时间不变
    float vel[3]{};          // 目标速度（米 / 秒），用来外推
    float maxFlight = 0;     // 有飞行时间的子弹最多预判多少秒；0 = 开火当帧结算
    int64_t sampleQpc = 0;   // 目标点是什么时候读到的（QueryPerformanceCounter，全系统一致）
    int64_t heartbeatQpc = 0; // 浮窗最后一次写；超过 0.3 秒没更新，DLL 就当没开
};

struct Shared {
    uint32_t magic;
    uint32_t version;
    volatile LONG dllState;  // DLL 写：1 = 钩子挂好了；0 = 没挂 / 正在卸
    volatile LONG seq;       // 浮窗写 req 前后各加 1，奇数 = 正在写
    Request req;
    volatile LONG shots;     // DLL 写：改过方向的发数（累计）
    uint32_t lastShotTrack;
    int64_t lastShotQpc;
    int32_t patchedSlots;    // DLL 写：换掉了几个虚表槽
    // DLL 写：最近一发改过方向的子弹，游戏最后实际用的起点和方向（弹道核对用）。先写字段，最后 lastShotSeq 加 1
    struct Shot {
        int64_t qpc;
        float start[4];      // 传进来的起点
        float finalStart[4]; // 原函数算完的起点（可能沿方向挪过）
        float finalDir[4];   // 原函数算完的方向（带散布）
        float aimPoint[4];   // 我们瞄的点（已外推）
    } lastShot;
    volatile LONG lastShotSeq;
};

inline void Publish(Shared* sh, const Request& r)
{
    InterlockedIncrement(&sh->seq);
    MemoryBarrier();
    sh->req = r;
    MemoryBarrier();
    InterlockedIncrement(&sh->seq);
}

// 读一份完整的请求；正好在写就重试几次，还不行就放弃（这一发按原样打）
inline bool ReadRequest(const Shared* sh, Request& out)
{
    for (int i = 0; i < 8; ++i) {
        const LONG a = sh->seq;
        if (a & 1) {
            YieldProcessor();
            continue;
        }
        MemoryBarrier();
        out = sh->req;
        MemoryBarrier();
        if (sh->seq == a)
            return true;
    }
    return false;
}

} // namespace magicipc
