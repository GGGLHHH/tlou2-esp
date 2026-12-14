#pragma once

#include <windows.h>

#include <cstdio>
#include <string>

// 设置存在 exe 旁边的 tlou2_esp.ini
struct Settings {
    bool espEnabled = true;
    bool headMarker = true;
    bool skeleton = true;
    bool healthBar = true;
    bool drawDistance = true;
    bool drawCount = true;
    bool showNonHostile = false; // 同伴、盟友、中立
    bool showCorpses = false;
    float maxDist = 150.0f;
    float colorEnemy[4] = { 1.0f, 0.25f, 0.22f, 1.0f };
    float colorFriend[4] = { 0.35f, 0.85f, 0.55f, 0.85f };
    float colorNeutral[4] = { 0.80f, 0.80f, 0.85f, 0.70f };

    bool infiniteAmmo = true;
    bool noReload = true;
    bool noRecoil = true;
    bool bestAccuracy = true;
    bool zeroSpread = true;

    bool occlusion = true;       // 被挡住的敌人用另一种颜色
    bool aimVisibleOnly = true;  // 自瞄不锁被挡住的
    bool magicBullet = true;     // 锁着目标时每一发直接朝目标飞
    bool aimSilent = false;      // 静默瞄准：镜头不动，只改弹道
    bool allowDaily = false;     // 每日挑战里也启用（默认停用：有全球排行榜；用户 2026-12-09 纯离线玩，自己打开）

    bool pickCollectibles = true; // 收藏品 / 日记条目 / 训练手册
    bool pickSupplies = false;    // 弹药、材料、瓶子砖块（用户 2026-12-08：只要收藏品，物资不需要）
    float supplyDist = 25.0f;     // 物资画多远
    bool pickTraps = true;        // 陷阱：绊线雷（用户 2026-12-10：被绊线雷炸死好几次）
    bool pickInteracts = true;    // 交互点：门、钻缝、梯子、绳子、托举点（用户 2026-12-10：常迷路）
    float interactDist = 30.0f;
    bool safeCodes = true;        // 转保险柜密码盘时在屏幕上方显示密码（用户 2026-12-11）
    bool aimTraps = true;         // 自瞄也锁绊线雷（当普通敌人：魔法子弹、障碍判断照样生效）
    float colorHidden[4] = { 0.55f, 0.68f, 1.0f, 0.75f };

    bool aimEnabled = true;
    int aimKey = VK_RBUTTON;     // 按住这个键才锁；0 = 不用按键，举枪就锁
    int aimPriority = 0;         // 选目标：0 = 离人物最近（用户定的默认），1 = 离准星最近
    bool aimChest = false;       // 瞄胸口而不是头
    bool aimFovCircle = false;   // 画出锁定范围
    float aimFov = 12.0f;        // 只锁准星这个角度以内的
    float aimSpeed = 8.0f;       // 转速（每秒几个 90 度）
    float aimMaxDist = 80.0f;

    static std::wstring Dir()
    {
        wchar_t buf[MAX_PATH];
        GetModuleFileNameW(nullptr, buf, MAX_PATH);
        std::wstring p(buf);
        return p.substr(0, p.find_last_of(L"\\/") + 1);
    }
    static std::wstring Path() { return Dir() + L"tlou2_esp.ini"; }

    template <typename BoolFn, typename FloatFn>
    void Visit(BoolFn&& b, FloatFn&& f)
    {
        b(L"enabled", espEnabled);
        b(L"head", headMarker);
        b(L"skeleton", skeleton);
        b(L"health", healthBar);
        b(L"distance", drawDistance);
        b(L"count", drawCount);
        b(L"non_hostile", showNonHostile);
        b(L"corpses", showCorpses);
        f(L"max_dist", maxDist);
        b(L"infinite_ammo", infiniteAmmo);
        b(L"no_reload", noReload);
        b(L"no_recoil", noRecoil);
        b(L"best_accuracy", bestAccuracy);
        b(L"zero_spread", zeroSpread);
        b(L"occlusion", occlusion);
        b(L"aim_visible_only", aimVisibleOnly);
        b(L"magic_bullet", magicBullet);
        b(L"aim_silent", aimSilent);
        b(L"allow_daily", allowDaily);
        b(L"pick_collectibles", pickCollectibles);
        b(L"pick_supplies", pickSupplies);
        f(L"supply_dist", supplyDist);
        b(L"pick_traps", pickTraps);
        b(L"pick_interacts", pickInteracts);
        f(L"interact_dist", interactDist);
        b(L"safe_codes", safeCodes);
        b(L"aim_traps", aimTraps);
        for (int i = 0; i < 4; ++i) {
            wchar_t k[24];
            swprintf(k, 24, L"hidden_c%d", i);
            f(k, colorHidden[i]);
        }
        b(L"aim_enabled", aimEnabled);
        b(L"aim_chest", aimChest);
        b(L"aim_fov_circle", aimFovCircle);
        f(L"aim_fov", aimFov);
        f(L"aim_speed", aimSpeed);
        f(L"aim_max_dist", aimMaxDist);
        for (int i = 0; i < 4; ++i) {
            wchar_t k[24];
            swprintf(k, 24, L"enemy_c%d", i);
            f(k, colorEnemy[i]);
            swprintf(k, 24, L"friend_c%d", i);
            f(k, colorFriend[i]);
            swprintf(k, 24, L"neutral_c%d", i);
            f(k, colorNeutral[i]);
        }
    }

    void Load()
    {
        const std::wstring p = Path();
        aimKey = static_cast<int>(GetPrivateProfileIntW(L"esp", L"aim_key", aimKey, p.c_str())) & 0xFF;
        aimPriority = GetPrivateProfileIntW(L"esp", L"aim_priority", aimPriority, p.c_str()) != 0 ? 1 : 0;
        Visit(
            [&](const wchar_t* k, bool& v) { v = GetPrivateProfileIntW(L"esp", k, v, p.c_str()) != 0; },
            [&](const wchar_t* k, float& v) {
                wchar_t s[64];
                GetPrivateProfileStringW(L"esp", k, L"", s, 64, p.c_str());
                if (s[0])
                    v = static_cast<float>(_wtof(s));
            });
    }

    void Save()
    {
        const std::wstring p = Path();
        auto w = [&](const wchar_t* k, double v) {
            wchar_t s[64];
            swprintf(s, 64, L"%g", v);
            WritePrivateProfileStringW(L"esp", k, s, p.c_str());
        };
        Visit([&](const wchar_t* k, bool& v) { w(k, v ? 1 : 0); }, [&](const wchar_t* k, float& v) { w(k, v); });
        w(L"aim_key", aimKey);
        w(L"aim_priority", aimPriority);
    }
};