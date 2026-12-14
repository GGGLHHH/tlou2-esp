// tlou2-esp：《最后生还者 第二部 复刻版》单机辅助（外部覆盖层，只读内存，不注入）。
// Insert 开关菜单，F6 开关自瞄，End 退出。自瞄按住鼠标右键时生效（菜单里可换键）。
// 命令行：--no-menu 启动时不弹菜单（不抢焦点）；--quit 让正在跑的实例退出；
//         --always-draw 游戏不在前台也照画（截图核对用）。
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <iterator>
#include <share.h>
#include <set>
#include <string>
#include <utility>

#include "game.h"
#include "imgui.h"
#include "overlay.h"
#include "settings.h"

namespace {

constexpr wchar_t kQuitEvent[] = L"Local\\tlou2_esp_quit";

Settings g_cfg;
FILE* g_log = nullptr;
ULONGLONG g_start = 0;

// 运行记录写在 exe 旁边的 tlou2_esp.log，出问题先看它，不用在游戏里反复试
void Log(const char* fmt, ...)
{
    if (!g_log)
        return;
    fprintf(g_log, "[%8.2f] ", static_cast<double>(GetTickCount64() - g_start) / 1000.0);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(g_log, fmt, ap);
    va_end(ap);
    fputc('\n', g_log);
    fflush(g_log);
}

bool KeyPressed(int vk)
{
    static bool prev[256]{};
    const bool down = (GetAsyncKeyState(vk) & 0x8000) != 0;
    const bool pressed = down && !prev[vk];
    prev[vk] = down;
    return pressed;
}

// 拨动开关（代替复选框）
bool ToggleSwitch(const char* label, bool* v, const char* tooltip = nullptr)
{
    const float scale = ImGui::GetStyle().FontScaleDpi;
    const float height = ImGui::GetFrameHeight() * 0.78f;
    const float width = height * 1.9f;
    const float labelWidth = 190.0f * scale;
    ImGui::PushID(label);
    const ImVec2 start = ImGui::GetCursorScreenPos();
    const float rowHeight = ImGui::GetFrameHeight();
    const bool clicked = ImGui::InvisibleButton("##toggle", ImVec2(labelWidth + width, rowHeight));
    if (clicked)
        *v = !*v;
    const bool hovered = ImGui::IsItemHovered();
    if (tooltip)
        ImGui::SetItemTooltip("%s", tooltip);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec4* colors = ImGui::GetStyle().Colors;
    const ImVec2 textSize = ImGui::CalcTextSize(label);
    draw->AddText(ImVec2(start.x, start.y + (rowHeight - textSize.y) * 0.5f), ImGui::GetColorU32(ImGuiCol_Text), label);
    const ImVec2 p0(start.x + labelWidth, start.y + (rowHeight - height) * 0.5f);
    const ImVec2 p1(p0.x + width, p0.y + height);
    const ImVec4 off = hovered ? colors[ImGuiCol_FrameBgHovered] : colors[ImGuiCol_FrameBg];
    const ImVec4 on = hovered ? colors[ImGuiCol_SliderGrabActive] : colors[ImGuiCol_CheckMark];
    draw->AddRectFilled(p0, p1, ImGui::GetColorU32(*v ? on : off), height * 0.5f);
    const float r = height * 0.5f - 2.0f * scale;
    const float knobX = *v ? p1.x - height * 0.5f : p0.x + height * 0.5f;
    draw->AddCircleFilled(ImVec2(knobX, p0.y + height * 0.5f), r, IM_COL32(245, 247, 250, 255));
    ImGui::PopID();
    return clicked;
}

void SectionTitle(const char* text)
{
    ImGui::Spacing();
    ImGui::TextColored(ImGui::GetStyle().Colors[ImGuiCol_CheckMark], "%s", text);
    ImGui::Separator();
}

ImU32 ColorU32(const float c[4])
{
    return ImGui::ColorConvertFloat4ToU32(ImVec4(c[0], c[1], c[2], c[3]));
}

void ShadowText(ImDrawList* draw, ImVec2 pos, ImU32 col, const char* text)
{
    draw->AddText(ImVec2(pos.x + 1, pos.y + 1), IM_COL32(0, 0, 0, 210), text);
    draw->AddText(pos, col, text);
}

constexpr int kSkeletonLines[][2] = {
    { game::kHead, game::kNeck }, { game::kNeck, game::kChest }, { game::kChest, game::kPelvis },
    { game::kNeck, game::kLShoulder }, { game::kLShoulder, game::kLElbow }, { game::kLElbow, game::kLWrist },
    { game::kNeck, game::kRShoulder }, { game::kRShoulder, game::kRElbow }, { game::kRElbow, game::kRWrist },
    { game::kPelvis, game::kLHip }, { game::kLHip, game::kLKnee }, { game::kLKnee, game::kLAnkle },
    { game::kPelvis, game::kRHip }, { game::kRHip, game::kRKnee }, { game::kRKnee, game::kRAnkle },
};

void DrawEsp(const game::World& world)
{
    const ImVec2 size = overlay::Size();
    ImDrawList* draw = ImGui::GetBackgroundDrawList();
    const float scale = ImGui::GetStyle().FontScaleDpi;

    if (world.DailyRun()) {
        // 每日挑战有全球排行榜，在里面什么都不画
        const char* msg = "每日挑战中：辅助已停用";
        ShadowText(draw, ImVec2(size.x * 0.5f - ImGui::CalcTextSize(msg).x * 0.5f, 48.0f * scale), IM_COL32(255, 210, 90, 255), msg);
        return;
    }
    // 保险柜密码：转密码盘时在画面上方居中写大字。不受透视总开关管（用户 2026-12-11：互动的时候显示）
    for (const game::Pickup& pk : world.Pickups()) {
        if (pk.kind != game::PickupKind::Safe || !pk.active || pk.code < 0)
            continue;
        char code[24], buf[64];
        game::FormatSafeCode(pk.code, code, sizeof(code));
        snprintf(buf, sizeof(buf), "保险柜密码  %s", code);
        ImFont* font = ImGui::GetFont();
        const float fs = ImGui::GetFontSize() * 2.2f;
        const ImVec2 ts = font->CalcTextSizeA(fs, FLT_MAX, 0.0f, buf);
        const ImVec2 tp(size.x * 0.5f - ts.x * 0.5f, size.y * 0.18f);
        const float pad = 14.0f * scale;
        draw->AddRectFilled(ImVec2(tp.x - pad, tp.y - pad * 0.6f), ImVec2(tp.x + ts.x + pad, tp.y + ts.y + pad * 0.6f), IM_COL32(0, 0, 0, 165), 8.0f * scale);
        draw->AddText(font, fs, ImVec2(tp.x + 2, tp.y + 2), IM_COL32(0, 0, 0, 220), buf);
        draw->AddText(font, fs, tp, IM_COL32(255, 214, 80, 255), buf);
        break;
    }
    if (!g_cfg.espEnabled || !world.Cam().valid)
        return;

    const float focal = size.x * 0.5f / world.Cam().tanHalfH; // 1 米远处的 1 米占多少像素
    const float thick = std::max(1.0f, 1.6f * scale);
    int enemies = 0;
    for (const game::Npc& n : world.Npcs()) {
        const bool enemy = n.rel == game::Relation::Enemy;
        if (enemy && !n.dead)
            ++enemies;
        if (n.dead && !g_cfg.showCorpses)
            continue;
        if (!enemy && !g_cfg.showNonHostile)
            continue;
        if (n.dist > g_cfg.maxDist)
            continue;
        float hx, hy, depth;
        if (!world.WorldToScreen(n.head, size.x, size.y, hx, hy, &depth))
            continue;
        const float r = std::clamp(0.105f * focal / depth, 3.0f * scale, 60.0f * scale);
        const float margin = std::max(8.0f * r, 200.0f * scale); // 头在屏幕外一点点时身体还可能看得见
        if (hx < -margin || hx > size.x + margin || hy < -margin || hy > size.y + margin)
            continue;

        // 障碍判断：游戏自己判定被挡住（或者压根没在跟踪）的敌人换一种颜色
        const bool hidden = g_cfg.occlusion && enemy && n.vis != game::Vis::Visible;
        ImU32 col = ColorU32(hidden ? g_cfg.colorHidden : enemy ? g_cfg.colorEnemy : n.rel == game::Relation::Friend ? g_cfg.colorFriend : g_cfg.colorNeutral);
        if (n.dead)
            col = IM_COL32(150, 150, 150, 170);

        if (g_cfg.skeleton && depth < 80.0f) {
            ImVec2 pt[game::kBoneCount];
            uint32_t ok = 0;
            for (int b = 0; b < game::kBoneCount; ++b) {
                float sx, sy;
                if ((n.boneMask >> b & 1) && world.WorldToScreen(n.bones[b], size.x, size.y, sx, sy)) {
                    pt[b] = ImVec2(sx, sy);
                    ok |= 1u << b;
                }
            }
            const ImU32 lineCol = (col & 0x00FFFFFF) | 0xB0000000;
            for (const auto& ln : kSkeletonLines)
                if ((ok >> ln[0] & 1) && (ok >> ln[1] & 1))
                    draw->AddLine(pt[ln[0]], pt[ln[1]], lineCol, thick);
        }

        if (g_cfg.headMarker) {
            draw->AddCircle(ImVec2(hx, hy), r + 1.0f, IM_COL32(0, 0, 0, 160), 0, thick + 2.0f);
            draw->AddCircle(ImVec2(hx, hy), r, col, 0, thick);
            if (g_cfg.occlusion && enemy && !n.dead && !hidden) // 看得见的：圈里加个实心点
                draw->AddCircleFilled(ImVec2(hx, hy), std::max(1.5f, r * 0.2f), col);
        }

        if (world.Aim().locked && world.Aim().targetId == n.id) // 自瞄锁着的那个：头上加一个实心点
            draw->AddCircleFilled(ImVec2(hx, hy), std::max(2.5f * scale, r * 0.22f), IM_COL32(255, 220, 60, 235));

        if (g_cfg.healthBar && n.hasHealth && !n.dead) {
            const float w = std::max(2.6f * r, 26.0f * scale), h = std::max(3.0f, 4.0f * scale);
            const float frac = std::clamp(static_cast<float>(n.health) / static_cast<float>(n.maxHealth), 0.0f, 1.0f);
            const ImVec2 p0(hx - w * 0.5f, hy - r - 6.0f * scale - h);
            draw->AddRectFilled(ImVec2(p0.x - 1, p0.y - 1), ImVec2(p0.x + w + 1, p0.y + h + 1), IM_COL32(0, 0, 0, 170));
            const ImU32 barCol = IM_COL32(static_cast<int>(255 * (1.0f - frac)), static_cast<int>(60 + 170 * frac), 60, 235);
            draw->AddRectFilled(p0, ImVec2(p0.x + w * frac, p0.y + h), barCol);
        }

        if (g_cfg.drawDistance) {
            char buf[16];
            snprintf(buf, sizeof(buf), "%.0fm", n.dist);
            const ImVec2 ts = ImGui::CalcTextSize(buf);
            ShadowText(draw, ImVec2(hx - ts.x * 0.5f, hy + r + 3.0f * scale), (col & 0x00FFFFFF) | 0xD0000000, buf);
        }
    }

    // 拾取物：收藏品是金色大菱形、不限距离；物资小一号，近处才写名字
    for (const game::Pickup& pk : world.Pickups()) {
        if (pk.kind == game::PickupKind::Safe)
            continue;
        if (pk.kind == game::PickupKind::Interact) {
            // 交互点（找路用）：青色小圆圈 + 名字，近处才画
            if (pk.dist > g_cfg.interactDist)
                continue;
            float ix, iy;
            if (!world.WorldToScreen(pk.pos, size.x, size.y, ix, iy) || ix < 0 || ix > size.x || iy < 0 || iy > size.y)
                continue;
            const ImU32 ic = IM_COL32(90, 220, 255, 230);
            const float ir = 5.0f * scale;
            draw->AddCircle(ImVec2(ix, iy), ir + 1.0f * scale, IM_COL32(0, 0, 0, 170), 16, 3.5f * scale);
            draw->AddCircle(ImVec2(ix, iy), ir, ic, 16, 2.0f * scale);
            char buf[48];
            snprintf(buf, sizeof(buf), "%s · %.0f 米", pk.label, static_cast<double>(pk.dist));
            ShadowText(draw, ImVec2(ix + ir + 4.0f * scale, iy - ImGui::GetFontSize() * 0.5f), ic, buf);
            continue;
        }
        if (pk.kind == game::PickupKind::Trap) {
            if (!g_cfg.espEnabled || !g_cfg.pickTraps)
                continue;
            // 绊线雷：按骨架画出绊线（两根桩之间那段），炸药罐一个圆点，名字和距离一直写。60 米外不画。
            // 颜色跟敌人一样分：游戏判定看得见 = 红，被挡 = 「被挡」色，没在跟踪 = 暗红
            if (pk.dist > 60.0f)
                continue;
            const ImU32 tc = pk.vis == game::Vis::Visible ? IM_COL32(255, 60, 50, 240)
                : pk.vis == game::Vis::Occluded ? ImGui::ColorConvertFloat4ToU32(ImVec4(g_cfg.colorHidden[0], g_cfg.colorHidden[1], g_cfg.colorHidden[2], g_cfg.colorHidden[3]))
                : IM_COL32(190, 80, 70, 200);
            for (int i = 0; i + 1 < pk.wireCount; ++i) {
                float ax, ay, bx, by;
                if (!world.WorldToScreen(pk.wire[i], size.x, size.y, ax, ay) || !world.WorldToScreen(pk.wire[i + 1], size.x, size.y, bx, by))
                    continue;
                draw->AddLine(ImVec2(ax, ay), ImVec2(bx, by), IM_COL32(0, 0, 0, 170), 5.0f * scale);
                draw->AddLine(ImVec2(ax, ay), ImVec2(bx, by), tc, 2.5f * scale);
            }
            const game::Vec3 bomb = pk.vis != game::Vis::Unknown ? pk.aim : game::Vec3{ pk.pos.x, pk.pos.y + 0.25f, pk.pos.z };
            float px, py;
            if (!world.WorldToScreen(bomb, size.x, size.y, px, py) || px < 0 || px > size.x || py < 0 || py > size.y)
                continue;
            const float tr = 5.0f * scale;
            draw->AddCircleFilled(ImVec2(px, py), tr + 1.5f * scale, IM_COL32(0, 0, 0, 170));
            draw->AddCircleFilled(ImVec2(px, py), tr, tc);
            char buf[64];
            snprintf(buf, sizeof(buf), "%s%s · %.0f 米", pk.label, pk.vis == game::Vis::Occluded ? "（被挡）" : "", static_cast<double>(pk.dist));
            ShadowText(draw, ImVec2(px + tr + 4.0f * scale, py - ImGui::GetFontSize() * 0.5f), tc, buf);
            continue;
        }
        const bool treasure = pk.kind == game::PickupKind::Collectible || pk.kind == game::PickupKind::Journal || pk.kind == game::PickupKind::Manual;
        const bool closed = pk.kind == game::PickupKind::Container;
        if (!treasure && pk.dist > g_cfg.supplyDist)
            continue;
        float px, py;
        if (!world.WorldToScreen(pk.pos, size.x, size.y, px, py) || px < 0 || px > size.x || py < 0 || py > size.y)
            continue;
        const ImU32 pc = treasure ? IM_COL32(255, 208, 64, 255) : closed ? IM_COL32(140, 200, 255, 235)
            : pk.kind == game::PickupKind::Ammo ? IM_COL32(255, 150, 70, 235) : IM_COL32(170, 240, 200, 225);
        const float pr = (treasure ? 7.0f : 4.0f) * scale;
        draw->AddNgonFilled(ImVec2(px, py), pr + 1.5f * scale, IM_COL32(0, 0, 0, 170), 4);
        draw->AddNgonFilled(ImVec2(px, py), pr, pc, 4);
        { // 名字一直写，不看距离（用户 2026-12-08 要的）
            char buf[96];
            if (treasure && !pk.name.empty())
                snprintf(buf, sizeof(buf), "%s · %s · %.0f 米", pk.label, pk.name.c_str(), static_cast<double>(pk.dist));
            else if (closed && pk.known)
                snprintf(buf, sizeof(buf), "未开 · %s · %.0f 米", pk.label, static_cast<double>(pk.dist));
            else if (!treasure && pk.amount > 1)
                snprintf(buf, sizeof(buf), "%s ×%d · %.0f 米", pk.label, pk.amount, static_cast<double>(pk.dist));
            else
                snprintf(buf, sizeof(buf), "%s · %.0f 米", pk.label, static_cast<double>(pk.dist));
            ShadowText(draw, ImVec2(px + pr + 4.0f * scale, py - ImGui::GetFontSize() * 0.5f), pc, buf);
        }
    }

    if ((g_cfg.aimEnabled || g_cfg.aimSilent) && g_cfg.aimFovCircle) {
        const float rr = std::tan(g_cfg.aimFov * 3.14159265f / 180.0f) * focal;
        draw->AddCircle(ImVec2(size.x * world.Cam().retX, size.y * world.Cam().retY), rr, IM_COL32(255, 255, 255, 70), 96, thick); // 以准星为圆心
    }

    if (g_cfg.drawCount) {
        char buf[64];
        snprintf(buf, sizeof(buf), g_cfg.aimEnabled ? "敌人 %d · 自瞄开" : "敌人 %d", enemies);
        ShadowText(draw, ImVec2(size.x * 0.5f - ImGui::CalcTextSize(buf).x * 0.5f, 48.0f * scale), IM_COL32(255, 210, 90, 255), buf);
    }
}

void DrawMenu(const game::World& world, bool& running)
{
    const float scale = ImGui::GetStyle().FontScaleDpi;
    ImGui::SetNextWindowSize(ImVec2(440 * scale, 0), ImGuiCond_Always);
    ImGui::SetNextWindowPos(ImVec2(60 * scale, 120 * scale), ImGuiCond_FirstUseEver);
    ImGui::Begin("最后生还者 2 辅助", nullptr, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize);
    ImGui::TextDisabled("版本 %s", TLOU2_ESP_VERSION);

    const game::Stats& st = world.GetStats();
    const ImVec4 warn(1.0f, 0.55f, 0.4f, 1.0f);
    if (!world.Attached())
        ImGui::TextColored(warn, "等待游戏 tlou-ii.exe …");
    else if (!world.VersionOk())
        ImGui::TextColored(warn, "游戏版本对不上（时间戳 %08X），已停用", world.SeenTimestamp());
    else if (world.DailyRun())
        ImGui::TextColored(warn, "每日挑战中，已停用");
    else
        ImGui::TextDisabled("相机 %s · 角色 %d · 活着的敌人 %d · 读取 %.0f 微秒",
            world.Cam().valid ? "正常" : "未就绪", st.npcs, st.enemiesAlive, st.updateUs);

    SectionTitle("透视");
    ToggleSwitch("敌人透视", &g_cfg.espEnabled, "总开关");
    ToggleSwitch("头部圆圈", &g_cfg.headMarker);
    ToggleSwitch("骨架", &g_cfg.skeleton, "80 米以内画骨架线");
    ToggleSwitch("血条", &g_cfg.healthBar);
    ToggleSwitch("距离", &g_cfg.drawDistance);
    ToggleSwitch("敌人数量", &g_cfg.drawCount);
    ToggleSwitch("障碍判断", &g_cfg.occlusion, "读游戏自己为瞄准辅助记的「看不看得见」：看得见 = 敌人颜色加实心点，被挡住 = 另一种颜色");
    ToggleSwitch("显示同伴和中立", &g_cfg.showNonHostile, "按游戏自己的阵营关系区分，剧情里换阵营也跟着变");
    ToggleSwitch("显示尸体", &g_cfg.showCorpses);
    ToggleSwitch("收藏品", &g_cfg.pickCollectibles, "剧情里的收藏品、日记条目、训练手册，金色菱形、不限距离，名字一直显示。赴死之旅里没有收藏品");
    ToggleSwitch("物资", &g_cfg.pickSupplies, "弹药（橙）、材料和瓶子砖块（绿）、还没开过的容器（蓝）。名字一直显示");
    ImGui::SliderFloat("物资距离", &g_cfg.supplyDist, 5.0f, 80.0f, "%.0f 米");
    ToggleSwitch("交互点", &g_cfg.pickInteracts, "找路用：门、钻缝、梯子、绳子、托举点，青色圆圈");
    ImGui::SetNextItemWidth(220 * scale);
    ImGui::SliderFloat("交互点距离", &g_cfg.interactDist, 10.0f, 80.0f, "%.0f 米");
    ToggleSwitch("保险柜密码", &g_cfg.safeCodes, "转保险柜密码盘时在画面上方显示密码（读游戏里这个保险柜的设置），不受透视总开关管");
    ToggleSwitch("陷阱", &g_cfg.pickTraps, "绊线雷：画出绊线和炸药罐，60 米以内都画，炸过的不画。红 = 看得见，「被挡」色 = 游戏判定被挡住");
    ImGui::SetNextItemWidth(220 * scale);
    ImGui::SliderFloat("最远距离", &g_cfg.maxDist, 10.0f, 300.0f, "%.0f 米");
    ImGui::ColorEdit4("敌人", g_cfg.colorEnemy, ImGuiColorEditFlags_NoInputs);
    ImGui::SameLine();
    ImGui::ColorEdit4("被挡", g_cfg.colorHidden, ImGuiColorEditFlags_NoInputs);
    ImGui::SameLine();
    ImGui::ColorEdit4("同伴", g_cfg.colorFriend, ImGuiColorEditFlags_NoInputs);
    ImGui::SameLine();
    ImGui::ColorEdit4("中立", g_cfg.colorNeutral, ImGuiColorEditFlags_NoInputs);

    SectionTitle("武器");
    ToggleSwitch("无限弹药", &g_cfg.infiniteAmmo, "游戏自己的调试开关 Infinite Ammo");
    ToggleSwitch("无需换弹", &g_cfg.noReload, "游戏自己的调试开关 No Reload");
    ToggleSwitch("无后座力", &g_cfg.noRecoil, "关掉枪口上跳（Enable Firearm Kickback）和相机晃动");
    ToggleSwitch("超高精准度", &g_cfg.bestAccuracy, "强制最佳精度，并关掉准星和持枪的晃动");
    ToggleSwitch("零扩散", &g_cfg.zeroSpread, "子弹不带随机散布。这一项要改游戏代码（两处共 12 字节），关掉 / 退出时还原");
    if (world.SpreadPatchState() < 0)
        ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.4f, 1.0f), "零扩散没生效：游戏这段代码和预期的不一样");
    if (world.DailyRun())
        ImGui::TextDisabled("每日挑战中，以上都不生效");
    ToggleSwitch("每日挑战里也启用", &g_cfg.allowDaily, "每日挑战有全球排行榜，默认在里面整体停用。纯离线玩、成绩不上传时再打开");

    SectionTitle("自瞄");
    ToggleSwitch("自瞄（F6）", &g_cfg.aimEnabled, "举枪时准星自动转到附近敌人身上并跟住。转相机的是游戏自己的瞄准相机，不模拟鼠标");
    {
        // 按住哪个键才锁
        static const struct { int vk; const char* name; } keys[] = {
            { VK_RBUTTON, "鼠标右键" }, { VK_XBUTTON1, "鼠标侧键 1" }, { VK_XBUTTON2, "鼠标侧键 2" },
            { VK_LMENU, "左 Alt" }, { VK_LSHIFT, "左 Shift" }, { 0, "不用按键（举枪就锁）" },
        };
        int cur = 0;
        for (int i = 0; i < static_cast<int>(std::size(keys)); ++i)
            if (keys[i].vk == g_cfg.aimKey)
                cur = i;
        ImGui::SetNextItemWidth(220 * scale);
        if (ImGui::BeginCombo("按住时生效", keys[cur].name)) {
            for (int i = 0; i < static_cast<int>(std::size(keys)); ++i)
                if (ImGui::Selectable(keys[i].name, i == cur))
                    g_cfg.aimKey = keys[i].vk;
            ImGui::EndCombo();
        }
    }
    {
        const char* modes[] = { "离人物最近", "离准星最近" };
        ImGui::Combo("优先目标", &g_cfg.aimPriority, modes, 2);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("都只在锁定范围以内选。离人物最近：有更近的敌人进到范围里会换过去");
    }
    ToggleSwitch("瞄胸口", &g_cfg.aimChest, "关着 = 瞄头");
    ToggleSwitch("也锁绊线雷", &g_cfg.aimTraps, "把绊线雷的炸药罐当普通敌人：自瞄、魔法子弹、障碍判断都一样生效，按「优先目标」和敌人一起排");
    ToggleSwitch("不锁被挡住的", &g_cfg.aimVisibleOnly, "游戏判定被墙 / 掩体挡住的敌人不会被新锁上；已经锁着的躲进掩体不马上丢");
    ToggleSwitch("魔法子弹", &g_cfg.magicBullet, "锁着目标时，每一发的弹道直接指向目标（按目标和自己的移动外推），不用等镜头转到位。弹速不变；弓、弩、喷火器不生效");
    ToggleSwitch("显示锁定范围", &g_cfg.aimFovCircle);
    ImGui::SetNextItemWidth(220 * scale);
    ToggleSwitch("静默瞄准", &g_cfg.aimSilent, "按住瞄准键时，每一发都直接打向锁定范围内的敌人，镜头不动。不依赖自瞄开关；和自瞄一起开 = 镜头照样拉、子弹也直接命中。建议同时打开「显示锁定范围」");
    ImGui::SliderFloat("锁定范围", &g_cfg.aimFov, 2.0f, 45.0f, "准星 %.0f° 以内");
    ImGui::SetNextItemWidth(220 * scale);
    ImGui::SliderFloat("转速", &g_cfg.aimSpeed, 1.0f, 30.0f, "%.0f（越小越柔）");
    ImGui::SetNextItemWidth(220 * scale);
    ImGui::SliderFloat("自瞄距离", &g_cfg.aimMaxDist, 10.0f, 200.0f, "%.0f 米");
    if (world.Aim().locked)
        ImGui::TextDisabled("已锁定目标 %u · 夹角 %.2f° · %s", world.Aim().targetId, world.Aim().errDeg, world.Aim().aiming ? "举枪中" : "没举枪");

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::TextDisabled("Insert 菜单 · F6 自瞄开关 · End 退出");
    if (ImGui::Button("保存设置"))
        g_cfg.Save();
    ImGui::SameLine();
    if (ImGui::Button("退出"))
        running = false;
    ImGui::End();
}

// 每 5 秒一行统计，外加第一次见到的「类型 + 阵营」组合（用来认还没见过的敌人种类）
void LogStats(const game::World& world)
{
    static ULONGLONG last = 0;
    static int frames = 0, noHeadFrames = 0, readFails = 0;
    static double usSum = 0, usMax = 0;
    static std::set<std::pair<uint64_t, uint8_t>> seen;
    static int state = -1;

    const int now = !world.Attached() ? 0 : !world.VersionOk() ? 1 : world.DailyRun() ? 2 : 3;
    if (now != state) {
        state = now;
        static const char* names[] = { "没连上游戏", "版本对不上，停用", "每日挑战，停用", "正常" };
        Log("状态：%s（游戏 pid %lu，时间戳 %08X）", names[now], world.Pid(), world.SeenTimestamp());
    }

    const game::Stats& st = world.GetStats();
    ++frames;
    usSum += st.updateUs;
    usMax = std::max(usMax, st.updateUs);
    noHeadFrames += st.noHead;
    readFails += st.readFails;
    for (const game::Npc& n : world.Npcs()) {
        if (seen.insert({ n.typeId, n.faction }).second)
            Log("新种类：类型 %016llX 阵营 %u 关系 %d 关节位 %05X 血量 %d/%d", n.typeId, n.faction, static_cast<int>(n.rel), n.boneMask, n.health, n.maxHealth);
    }
    const ULONGLONG t = GetTickCount64();
    if (t - last < 5000)
        return;
    Log("帧 %d · 角色 %d · 活着的敌人 %d（画面内：看得见 %d / 被挡 %d / 没跟踪 %d，画面外 %d）· 头靠估算 %d 次 · 读失败 %d 次 · 读取平均 %.0f 微秒、最长 %.0f 微秒 · 相机 %d · 零扩散补丁 %d · 拾取物 %d（收藏品 %d，扫描 %.1f 毫秒）",
        frames, st.npcs, st.enemiesAlive, st.visible, st.occluded, st.untracked, st.offscreen, noHeadFrames, readFails, frames ? usSum / frames : 0.0, usMax,
        world.Cam().valid ? 1 : 0, world.SpreadPatchState(), static_cast<int>(world.Pickups().size()), world.CollectibleCount(), world.PickupScanMs());
    last = t;
    frames = noHeadFrames = readFails = 0;
    usSum = usMax = 0;
}

} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR cmdLine, int)
{
    const std::wstring args = cmdLine ? cmdLine : L"";
    if (args.find(L"--quit") != std::wstring::npos) {
        if (HANDLE ev = OpenEventW(EVENT_MODIFY_STATE, FALSE, kQuitEvent)) {
            SetEvent(ev);
            CloseHandle(ev);
        }
        return 0;
    }

    // 单实例
    HANDLE mutex = CreateMutexW(nullptr, TRUE, L"Local\\tlou2_esp_single");
    if (GetLastError() == ERROR_ALREADY_EXISTS)
        return 0;
    HANDLE quitEvent = CreateEventW(nullptr, TRUE, FALSE, kQuitEvent);

    g_start = GetTickCount64();
    g_log = _wfsopen((Settings::Dir() + L"tlou2_esp.log").c_str(), L"w", _SH_DENYNO); // 运行中也能被别的程序读
    Log("启动，版本 %s，pid %lu", TLOU2_ESP_VERSION, GetCurrentProcessId());

    g_cfg.Load();
    if (!overlay::Create()) {
        Log("覆盖层创建失败");
        return 1;
    }

    game::World world;
    {
        // 每次启动重开一份逐帧自瞄记录（表头在这里写）
        const std::wstring trace = Settings::Dir() + L"tlou2_esp_aim.csv";
        FILE* f = nullptr;
        if (_wfopen_s(&f, trace.c_str(), L"w") == 0 && f) {
            fputs("lock,ms,fov,err,err_right,err_up,dist,aiming,flag,cam_x,cam_y,cam_z,fwd_x,fwd_y,fwd_z,tgt_x,tgt_y,tgt_z,npc_x,npc_y,npc_z\n", f);
            fclose(f);
        }
        world.SetAimTracePath(trace);
    }
    bool running = true;
    bool menu = args.find(L"--no-menu") == std::wstring::npos;
    const bool alwaysDraw = args.find(L"--always-draw") != std::wstring::npos;
    overlay::SetInteractive(menu);
    while (running) {
        if (!overlay::PumpMessages())
            break;
        if (KeyPressed(VK_INSERT)) {
            menu = !menu;
            overlay::SetInteractive(menu);
        }
        if (KeyPressed(VK_END) || (quitEvent && WaitForSingleObject(quitEvent, 0) == WAIT_OBJECT_0))
            break;
        if (KeyPressed(VK_F6)) {
            g_cfg.aimEnabled = !g_cfg.aimEnabled;
            Log("自瞄%s（F6）", g_cfg.aimEnabled ? "开" : "关");
        }

        overlay::WaitForVBlank();
        world.SetAllowDaily(g_cfg.allowDaily);
        world.Update();
        {
            game::WeaponMods wm;
            wm.infiniteAmmo = g_cfg.infiniteAmmo;
            wm.noReload = g_cfg.noReload;
            wm.noRecoil = g_cfg.noRecoil;
            wm.bestAccuracy = g_cfg.bestAccuracy;
            wm.zeroSpread = g_cfg.zeroSpread;
            world.UpdateWeaponMods(wm);
        }
        // 自瞄锁绊线雷要用到扫描结果：透视里关了陷阱也照样扫，只是不画
        world.UpdatePickups(g_cfg.espEnabled && g_cfg.pickCollectibles, g_cfg.espEnabled && g_cfg.pickSupplies,
            (g_cfg.espEnabled && g_cfg.pickTraps) || ((g_cfg.aimEnabled || g_cfg.aimSilent) && g_cfg.aimTraps), g_cfg.espEnabled && g_cfg.pickInteracts, g_cfg.safeCodes);
        {
            // 自瞄只在游戏窗口在前台时工作
            const HWND fgw = GetForegroundWindow();
            game::AimParams ap;
            const bool held = g_cfg.aimKey == 0 || (GetAsyncKeyState(g_cfg.aimKey) & 0x8000) != 0;
            // 松开瞄准键后魔法子弹再留半秒：扣了扳机马上松键时，那一发常常还没真正打出去
            static ULONGLONG lastHeld = 0;
            const ULONGLONG tick = GetTickCount64();
            if (held)
                lastHeld = tick;
            // 三个开关互不影响：自瞄 = 按住时拉镜头；魔法子弹 / 静默瞄准 = 子弹直接打向锁定的目标（静默不依赖自瞄开关）
            const bool bullets = (g_cfg.aimEnabled && g_cfg.magicBullet) || g_cfg.aimSilent;
            const bool tail = !held && bullets && lastHeld && tick - lastHeld < 500;
            ap.enabled = (g_cfg.aimEnabled || g_cfg.aimSilent) && (held || tail) && fgw && fgw == world.GameWindow();
            ap.camera = held && g_cfg.aimEnabled;
            ap.fovDeg = g_cfg.aimFov;
            ap.speed = g_cfg.aimSpeed;
            ap.maxDist = g_cfg.aimMaxDist;
            ap.chest = g_cfg.aimChest;
            ap.visibleOnly = g_cfg.aimVisibleOnly;
            ap.magicBullet = g_cfg.aimEnabled && g_cfg.magicBullet;
            ap.silent = g_cfg.aimSilent;
            ap.nearestToPlayer = g_cfg.aimPriority == 0;
            ap.traps = g_cfg.aimTraps;
            world.UpdateAim(ap);
            for (const std::string& ev : world.TakeEvents())
                Log("%s", ev.c_str());
        }
        overlay::FollowWindow(world.GameWindow());
        overlay::KeepAbove(world.GameWindow());

        overlay::BeginFrame();
        // 切到别的窗口时不画：覆盖层是置顶的，不然标记会浮在别的程序上面
        const HWND fg = GetForegroundWindow();
        if (alwaysDraw || menu || (fg && fg == world.GameWindow()))
            DrawEsp(world);
        if (menu)
            DrawMenu(world, running);
        overlay::EndFrame();
        LogStats(world);
    }

    Sleep(110); // 武器开关每 100 毫秒才核对一次，等过这一格再写回原值
    world.ReleaseWeaponMods();
    world.ReleaseAim(); // 撤掉瞄准请求、恢复原值
    world.ReleaseHook(); // 让注入的 DLL 摘钩子、自己卸掉
    for (const std::string& ev : world.TakeEvents())
        Log("%s", ev.c_str());
    g_cfg.Save();
    Log("退出");
    overlay::Destroy();
    if (g_log)
        fclose(g_log);
    if (quitEvent)
        CloseHandle(quitEvent);
    if (mutex)
        CloseHandle(mutex);
    return 0;
}