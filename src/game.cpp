#include "game.h"

#include "textdb.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iterator>

namespace game {
namespace {

constexpr wchar_t kExeName[] = L"tlou-ii.exe";

// 和 Bone 枚举一一对应。骨架里关节带明文名字，序号随骨架变，所以按名字哈希查
constexpr uint64_t kBoneSids[kBoneCount] = {
    Sid("headb"), Sid("neck"), Sid("spined"), Sid("pelvis"),
    Sid("l_shoulder"), Sid("l_elbow"), Sid("l_wrist"), Sid("r_shoulder"), Sid("r_elbow"), Sid("r_wrist"),
    Sid("l_upper_leg"), Sid("l_knee"), Sid("l_ankle"), Sid("r_upper_leg"), Sid("r_knee"), Sid("r_ankle"),
    Sid("l_eyeball"), Sid("r_eyeball"),
};

constexpr uint32_t kMaxJoints = 4000;

template <typename T>
T At(const uint8_t* p, size_t off)
{
    T v;
    std::memcpy(&v, p + off, sizeof(T));
    return v;
}

bool Finite(const Vec3& v)
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

bool SaneAddr(uintptr_t a)
{
    return a > 0x10000 && a < 0x7FFFFFFFFFFFull;
}

bool BitSet(const std::vector<uint64_t>& bits, uint32_t i)
{
    return i / 64 < bits.size() && ((bits[i / 64] >> (i % 64)) & 1);
}

} // namespace

void World::TryAttach()
{
    if (attached_ && proc_.IsAlive())
        return;
    if (attached_) {
        proc_.Detach();
        attached_ = false;
        versionOk_ = false;
        skeletons_.clear();
        aim_ = AimState{};
        baseFov_ = 0;
        for (DbgFlag& f : dbgFlags_) {
            f.have = f.haveRec = false;
            f.recData = 0;
        }
        for (CodePatch& cp : spreadPatches_)
            cp.applied = false;
        modsApplied_ = 0;
        spreadState_ = 0;
        magic_ = MagicState{};
        hook_.Reset();
    }
    const ULONGLONG now = GetTickCount64();
    if (now - lastAttachTry_ < 1000)
        return;
    lastAttachTry_ = now;
    if (!proc_.Attach(kExeName))
        return;
    attached_ = true;
    lastSlowRead_ = 0;
    // 认版本：PE 头里的时间戳。对不上就不读任何游戏数据
    const uint32_t lfanew = proc_.Read<uint32_t>(proc_.Base() + 0x3C);
    seenTimestamp_ = lfanew && lfanew < 0x1000 ? proc_.Read<uint32_t>(proc_.Base() + lfanew + 8) : 0;
    versionOk_ = seenTimestamp_ == kBuildTimestamp;
}

void World::Update()
{
    const auto t0 = std::chrono::steady_clock::now();
    TryAttach();
    npcs_.clear();
    cam_.valid = false;
    playerValid_ = false;
    stats_ = {};
    if (!attached_)
        return;

    const ULONGLONG now = GetTickCount64();
    const bool slow = now - lastSlowRead_ >= 1000;
    if (slow) {
        lastSlowRead_ = now;
        proc_.RefreshWindow();
    }
    if (!versionOk_)
        return;
    if (slow) {
        ReadFactions();
        ReadModeFlags();
        if (skeletons_.size() > 256)
            skeletons_.clear();
        // 游戏算准星时，这两个开关任一打开就不加晃动那一项
        reticleSwayOff_ = proc_.Read<uint8_t>(proc_.Base() + kDbgNoReticleSwayRva) != 0 || proc_.Read<uint8_t>(proc_.Base() + kDbgNoWeaponSwayRva) != 0;
        for (auto it = boneCache_.begin(); it != boneCache_.end();) {
            ULONGLONG newest = 0;
            for (ULONGLONG t : it->second.at)
                newest = std::max(newest, t);
            it = now - newest > 5000 ? boneCache_.erase(it) : std::next(it);
        }
    }

    ReadCamera();
    ReadPlayer();
    if (!dailyRun_ && cam_.valid) {
        ReadNpcs();
        ReadVisibility();
    }
    stats_.updateUs = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
}

void World::ReadCamera()
{
    uint8_t buf[kCamReadSize];
    if (!proc_.ReadRaw(proc_.Base() + kRenderCameraRva, buf, sizeof(buf)))
        return;
    const float fov = At<float>(buf, kCamFov);
    if (!(fov > 5.0f && fov < 170.0f))
        return;
    float view[16], proj[16];
    std::memcpy(view, buf + kCamView, sizeof(view));
    std::memcpy(proj, buf + kCamProj, sizeof(proj));
    proj[8] = proj[9] = 0.0f; // 去掉抗锯齿的逐帧亚像素抖动，不然画出来的标记跟着晃
    if (std::fabs(proj[0]) > 1e-4f && std::fabs(proj[5]) > 1e-4f)
        cam_.aspect = std::fabs(proj[5] / proj[0]);
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
            cam_.vp[r * 4 + c] = view[r * 4] * proj[c] + view[r * 4 + 1] * proj[4 + c] + view[r * 4 + 2] * proj[8 + c] + view[r * 4 + 3] * proj[12 + c];
    float sum = 0;
    for (float v : cam_.vp) {
        if (!std::isfinite(v))
            return;
        sum += std::fabs(v);
    }
    cam_.pos = At<Vec3>(buf, kCamWorld + 0x30);
    cam_.fwd = At<Vec3>(buf, kCamWorld + 0x20);
    cam_.right = At<Vec3>(buf, kCamWorld + 0x00);
    cam_.up = At<Vec3>(buf, kCamWorld + 0x10);
    cam_.fovDeg = fov;
    cam_.tanHalfH = std::tan(fov * 0.5f * 3.14159265f / 180.0f);
    cam_.valid = Finite(cam_.pos) && sum > 1e-3f;
    const uintptr_t comp0 = proc_.Read<uintptr_t>(proc_.Base() + kComponentsRva);
    const bool mirrored = SaneAddr(comp0) && proc_.Read<uint8_t>(comp0 + kMirrorFlagOff) != 0;
    if (mirrored != cam_.mirrored)
        events_.emplace_back(mirrored ? "画面镜像：开（赴死之旅的镜像修改项），透视左右翻转" : "画面镜像：关");
    cam_.mirrored = mirrored;
}

void World::ReadPlayer()
{
    targeting_ = 0;
    const uintptr_t node = proc_.Read<uintptr_t>(proc_.Base() + kPlayerHandleRva);
    const uint32_t id = proc_.Read<uint32_t>(proc_.Base() + kPlayerIdRva);
    if (!SaneAddr(node) || !id)
        return;
    const uintptr_t p = proc_.Read<uintptr_t>(node + 8);
    uint8_t blk[kProcFaction + 8];
    if (!SaneAddr(p) || !proc_.ReadRaw(p, blk, sizeof(blk)) || At<uint32_t>(blk, kProcId) != id)
        return;
    playerAddr_ = p;
    targeting_ = proc_.Read<uintptr_t>(p + kPlayerTargeting);
    playerPos_ = At<Vec3>(blk, kProcPos);
    playerFaction_ = blk[kProcFaction];
    playerValid_ = Finite(playerPos_);

    // 准星位置（和游戏自己算准星的函数 0xC725B0 一样的加法）
    float a[10];
    const uintptr_t aim = proc_.Read<uintptr_t>(p + kPlayerAimComp);
    if (SaneAddr(aim) && proc_.ReadRaw(aim + 8, a, sizeof(a))) {
        const float sx = reticleSwayOff_ ? 0.0f : a[4], sy = reticleSwayOff_ ? 0.0f : a[5];
        const float x = (960.0f + a[0] + a[2] + sx + a[6] + a[8]) / 1920.0f;
        const float y = (540.0f + a[1] + a[3] + sy + a[7] + a[9]) / 1080.0f;
        if (x > 0.2f && x < 0.8f && y > 0.2f && y < 0.8f) {
            cam_.retX = x;
            cam_.retY = y;
        }
    }
}

void World::ReadFactions()
{
    factionCount_ = 0;
    uint8_t hdr[0x18];
    if (!proc_.ReadRaw(proc_.Base() + kFactionMgrRva, hdr, sizeof(hdr)))
        return;
    const uint8_t count = hdr[0];
    const uintptr_t enemyP = At<uintptr_t>(hdr, 0x08), friendP = At<uintptr_t>(hdr, 0x10);
    if (count == 0 || count > 64 || !SaneAddr(enemyP) || !SaneAddr(friendP))
        return;
    const size_t words = (static_cast<size_t>(count) * count + 63) / 64;
    enemyBits_.assign(words, 0);
    friendBits_.assign(words, 0);
    if (proc_.ReadRaw(enemyP, enemyBits_.data(), words * 8) && proc_.ReadRaw(friendP, friendBits_.data(), words * 8))
        factionCount_ = count;
}

Relation World::RelationTo(uint8_t faction) const
{
    if (factionCount_ == 0) {
        // 矩阵读不到时退回游戏的默认表：1 Threat、3 Militia、4 Scar、5 Slaver、6 Infected 对玩家敌对；7 Buddy、8 Ally 友好
        if (faction == 1 || (faction >= 3 && faction <= 6))
            return Relation::Enemy;
        return faction == 2 || faction == 7 || faction == 8 ? Relation::Friend : Relation::Neutral;
    }
    if (faction >= factionCount_ || playerFaction_ >= factionCount_)
        return Relation::Neutral;
    const uint32_t idx = static_cast<uint32_t>(playerFaction_) * factionCount_ + faction;
    if (BitSet(enemyBits_, idx))
        return Relation::Enemy;
    return BitSet(friendBits_, idx) ? Relation::Friend : Relation::Neutral;
}

void World::ReadModeFlags()
{
    const bool rogue = proc_.Read<uint8_t>(proc_.Base() + kRogueModeRva) != 0;
    const uint32_t seed = proc_.Read<uint32_t>(proc_.Base() + kRogueDailySeedRva);
    const int32_t menuType = proc_.Read<int32_t>(proc_.Base() + kRogueMenuTypeRva);
    dailyRun_ = !allowDaily_ && rogue && (seed != 0 || menuType == 2);
}

const World::SkelInfo* World::Skeleton(uintptr_t skel)
{
    SkelInfo& si = skeletons_[skel];
    const ULONGLONG now = GetTickCount64();
    // 骨架是资源，地址基本不动；每 2 秒重查一次，防关卡卸载后地址被别的骨架复用
    if (si.resolvedAt && now - si.resolvedAt < 2000)
        return &si;
    si = SkelInfo{};
    std::fill(std::begin(si.idx), std::end(si.idx), static_cast<int16_t>(-1));
    si.resolvedAt = now;

    uint8_t hdr[kSkelJointNames + 8];
    if (!proc_.ReadRaw(skel, hdr, sizeof(hdr)))
        return &si;
    const uint32_t count = At<uint32_t>(hdr, kSkelJointCount);
    const uintptr_t namesP = At<uintptr_t>(hdr, kSkelJointNames);
    if (count == 0 || count > kMaxJoints || !SaneAddr(namesP))
        return &si;
    names_.resize(static_cast<size_t>(count) * 16);
    if (!proc_.ReadRaw(namesP, names_.data(), names_.size()))
        return &si;
    for (uint32_t j = 0; j < count; ++j) {
        const uint64_t sid = At<uint64_t>(names_.data(), static_cast<size_t>(j) * 16);
        for (int b = 0; b < kBoneCount; ++b) {
            if (sid == kBoneSids[b] && si.idx[b] < 0) {
                si.idx[b] = static_cast<int16_t>(j);
                si.maxIdx = std::max(si.maxIdx, static_cast<int>(j));
            }
        }
    }
    si.count = count;
    return &si;
}

bool World::ReadNpc(uintptr_t proc, uint32_t id, Npc& out)
{
    uint8_t blk[kProcReadSize];
    if (!proc_.ReadRaw(proc, blk, sizeof(blk)) || At<uint32_t>(blk, kProcId) != id) {
        ++stats_.readFails;
        return false;
    }
    out = Npc{};
    out.addr = proc;
    out.id = id;
    out.typeId = At<uint64_t>(blk, kProcTypeId);
    out.faction = blk[kProcFaction];
    out.rel = RelationTo(out.faction);
    out.pos = At<Vec3>(blk, kProcPos);
    if (!Finite(out.pos))
        return false;

    // 血量：游戏自己的死亡判定就是 当前血量 <= 0
    const uintptr_t hs = At<uintptr_t>(blk, kProcHealthSystem);
    int32_t h[6];
    if (SaneAddr(hs) && proc_.ReadRaw(hs + kHealthCur, h, sizeof(h))) {
        const int64_t maxHealth = static_cast<int64_t>(h[3]) + h[4] + h[5];
        if (maxHealth > 0 && maxHealth < 1000000 && h[0] <= maxHealth) {
            out.health = h[0];
            out.maxHealth = static_cast<int>(maxHealth);
            out.hasHealth = true;
            out.dead = h[0] <= 0;
        }
    }

    // 关节：只取用得到的那几个，世界坐标有效位没亮的不用（是上一次算的旧值）
    const uintptr_t anim = At<uintptr_t>(blk, kProcAnimData);
    uint8_t ab[kAnimReadSize];
    if (SaneAddr(anim) && proc_.ReadRaw(anim, ab, sizeof(ab))) {
        const uintptr_t skel = At<uintptr_t>(ab, kAnimSkeleton);
        const uintptr_t bitsP = At<uintptr_t>(ab, kAnimValidBits);
        const uintptr_t locsP = At<uintptr_t>(ab, kAnimWorldLocs);
        const SkelInfo* si = SaneAddr(skel) ? Skeleton(skel) : nullptr;
        if (si && si->maxIdx >= 0 && SaneAddr(bitsP) && SaneAddr(locsP)) {
            const size_t n = static_cast<size_t>(si->maxIdx) + 1;
            uint64_t valid[kMaxJoints / 64 + 1];
            joints_.resize(n * kJointLocSize);
            if (proc_.ReadRaw(locsP, joints_.data(), joints_.size()) && proc_.ReadRaw(bitsP, valid, (n + 63) / 64 * 8)) {
                for (int b = 0; b < kBoneCount; ++b) {
                    const int i = si->idx[b];
                    if (i < 0 || !((valid[i / 64] >> (i % 64)) & 1))
                        continue;
                    const Vec3 v = At<Vec3>(joints_.data(), static_cast<size_t>(i) * kJointLocSize);
                    // 离脚底 4 米以外的不可能是自己的关节（读到了正在搬家的数据）
                    if (!Finite(v) || std::fabs(v.x - out.pos.x) > 4 || std::fabs(v.y - out.pos.y) > 4 || std::fabs(v.z - out.pos.z) > 4)
                        continue;
                    out.bones[b] = v;
                    out.boneMask |= 1u << b;
                }
            }
        }
    }

    // 这一帧没读到的关节：250 毫秒内读到过就沿用（按脚底的位移平移过来）
    {
        BoneCache& bc = boneCache_[id];
        const ULONGLONG now = GetTickCount64();
        for (int b = 0; b < kBoneCount; ++b) {
            if (out.boneMask >> b & 1) {
                bc.bones[b] = out.bones[b];
                bc.posAt[b] = out.pos;
                bc.at[b] = now;
            } else if (bc.at[b] && now - bc.at[b] < 250) {
                out.bones[b] = { bc.bones[b].x + out.pos.x - bc.posAt[b].x, bc.bones[b].y + out.pos.y - bc.posAt[b].y, bc.bones[b].z + out.pos.z - bc.posAt[b].z };
                out.boneMask |= 1u << b;
            }
        }
    }

    const bool eyes = (out.boneMask >> kLEye & 1) && (out.boneMask >> kREye & 1);
    if (eyes) {
        // 眼睛在脸的前面，headb 在后脑下方，取中间当头的中心
        const Vec3& l = out.bones[kLEye];
        const Vec3& r = out.bones[kREye];
        out.head = { (l.x + r.x) * 0.5f, (l.y + r.y) * 0.5f, (l.z + r.z) * 0.5f };
        if (out.boneMask >> kHead & 1) {
            const Vec3& b = out.bones[kHead];
            out.head = { (out.head.x + b.x) * 0.5f, (out.head.y + b.y) * 0.5f, (out.head.z + b.z) * 0.5f };
        }
        out.hasHead = true;
    } else if (out.boneMask >> kHead & 1) {
        out.head = out.bones[kHead];
        out.hasHead = true;
    } else {
        out.head = { out.pos.x, out.pos.y + 1.5f, out.pos.z };
        ++stats_.noHead;
    }
    const Vec3 d{ out.head.x - cam_.pos.x, out.head.y - cam_.pos.y, out.head.z - cam_.pos.z };
    out.dist = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
    return true;
}

void World::ReadNpcs()
{
    const uintptr_t mgr = proc_.Read<uintptr_t>(proc_.Base() + kComponentsRva + kNpcManagerIndex * 8);
    uint8_t hdr[0x48];
    if (!SaneAddr(mgr) || !proc_.ReadRaw(mgr, hdr, sizeof(hdr)))
        return;
    // NpcManager：+0x08 元素基址，+0x18 占用位图，+0x20 位数，+0x40 元素步长
    const uintptr_t elemBase = At<uintptr_t>(hdr, 0x08), bitsP = At<uintptr_t>(hdr, 0x18);
    const uint32_t count = At<uint32_t>(hdr, 0x20);
    const uint64_t stride = At<uint64_t>(hdr, 0x40);
    if (!SaneAddr(elemBase) || !SaneAddr(bitsP) || count == 0 || count > 2048 || stride < 0x18 || stride > 0x400)
        return;
    std::vector<uint64_t> bits((count + 63) / 64);
    elems_.resize(static_cast<size_t>(count) * stride);
    if (!proc_.ReadRaw(bitsP, bits.data(), bits.size() * 8) || !proc_.ReadRaw(elemBase, elems_.data(), elems_.size()))
        return;

    for (uint32_t i = 0; i < count; ++i) {
        if (!BitSet(bits, i))
            continue;
        // 元素 +0x08 句柄节点，+0x10 进程 id；Process* = [节点+8]。每帧都重新取，对象会搬家
        const uint8_t* el = elems_.data() + static_cast<size_t>(i) * stride;
        const uintptr_t node = At<uintptr_t>(el, 0x08);
        const uint32_t id = At<uint32_t>(el, 0x10);
        if (!SaneAddr(node) || !id)
            continue;
        const uintptr_t proc = proc_.Read<uintptr_t>(node + 8);
        Npc n;
        if (!SaneAddr(proc) || proc == playerAddr_ || !ReadNpc(proc, id, n))
            continue;
        n.handleNode = node;
        ++stats_.npcs;
        if (n.rel == Relation::Enemy && !n.dead)
            ++stats_.enemiesAlive;
        npcs_.push_back(n);
    }
}

// 在设置系统的记录池里找这几个调试开关各自的「默认值记录」
void World::FindSettingRecords()
{
    for (DbgFlag& f : dbgFlags_)
        f.recData = 0;
    const uintptr_t sc = proc_.Base() + kSettingsControlRva;
    const uintptr_t pool = proc_.Read<uintptr_t>(sc + kSettingsPoolBase);
    const uint32_t count = proc_.Read<uint32_t>(sc + kSettingsMaxCount);
    if (!SaneAddr(pool) || count == 0 || count > 8192)
        return;
    settingsBuf_.resize(static_cast<size_t>(count) * kSettingSize);
    if (!proc_.ReadRaw(pool, settingsBuf_.data(), settingsBuf_.size()))
        return;
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t* rec = settingsBuf_.data() + static_cast<size_t>(i) * kSettingSize;
        const uintptr_t value = At<uintptr_t>(rec, kSettingValuePtr);
        if (!value || !(rec[kSettingFlags] & 8) || At<uint64_t>(rec, kSettingKey) != kSettingDefaultKey)
            continue;
        for (DbgFlag& f : dbgFlags_)
            if (value == proc_.Base() + f.rva)
                f.recData = pool + static_cast<uintptr_t>(i) * kSettingSize + kSettingData;
    }
}

void World::UpdateWeaponMods(const WeaponMods& m)
{
    const ULONGLONG now = GetTickCount64();
    const bool any = m.infiniteAmmo || m.noReload || m.noRecoil || m.bestAccuracy || m.zeroSpread;
    bool holding = spreadState_ != 0;
    for (const DbgFlag& f : dbgFlags_)
        holding = holding || f.have;
    for (const CodePatch& cp : spreadPatches_)
        holding = holding || cp.applied;
    if (!attached_ || !versionOk_ || (!any && !holding) || now - lastModsTick_ < 100)
        return;
    lastModsTick_ = now;
    if (now - lastSettingsScan_ >= 1000) { // 记录可能晚登记，也可能被回收重用，每秒重找一次
        lastSettingsScan_ = now;
        FindSettingRecords();
    }
    // 每日挑战里一律写回原值
    const bool allow = !dailyRun_;
    // 和 dbgFlags_ 的顺序对应：弹药、换弹、后座（枪口上跳 + 相机晃）、精度（散布 + 准星晃 + 手晃）
    const bool want[7] = { m.infiniteAmmo, m.noReload, m.noRecoil, m.noRecoil, m.bestAccuracy, m.bestAccuracy, m.bestAccuracy };
    int applied = 0;
    for (int i = 0; i < 7; ++i) {
        DbgFlag& f = dbgFlags_[i];
        const uintptr_t addr = proc_.Base() + f.rva;
        uint8_t cur = 0;
        if (!proc_.ReadRaw(addr, &cur, 1))
            continue;
        if (want[i] && allow) {
            if (!f.have) {
                if (!proc_.EnableWrite())
                    continue;
                f.orig = cur;
                f.have = true;
            }
            if (cur != f.onValue)
                proc_.Write(addr, f.onValue);
            // 归设置系统管的：把默认值记录也改了，不然它会按默认值把变量改回去
            uint8_t rec = 0;
            if (f.recData && proc_.ReadRaw(f.recData, &rec, 1) && rec != f.onValue) {
                if (!f.haveRec) {
                    f.origRec = rec;
                    f.haveRec = true;
                }
                proc_.Write(f.recData, f.onValue);
            }
            ++applied;
        } else if (f.have) {
            if (f.recData && f.haveRec)
                proc_.Write(f.recData, f.origRec);
            f.haveRec = false;
            proc_.Write(addr, f.orig);
            f.have = false;
        }
    }
    modsApplied_ = applied;
    ApplyCodePatches(m.zeroSpread && allow);
}

static double NowSec()
{
    static const double inv = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return 1.0 / static_cast<double>(f.QuadPart);
    }();
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return static_cast<double>(c.QuadPart) * inv;
}

void World::EndLock(const char* why)
{
    if (!aim_.active)
        return;
    const uint8_t zero = 0;
    proc_.Write(proc_.Base() + kAimReqRva, zero);
    aim_.active = false;
    aim_.reenableAt = GetTickCount64() + 60;
    char buf[320];
    snprintf(buf, sizeof(buf),
        "自瞄结束（%s）：目标 %u 类型 %016llX，持续 %.2f 秒，举枪 %d 帧，起始夹角 %.1f°，%s，收敛后平均 %.3f° 最大 %.3f°（%d 帧），启用位被游戏改回 %d 次",
        why, aim_.targetId, static_cast<unsigned long long>(aim_.targetType), static_cast<double>(GetTickCount64() - aim_.lockStart) / 1000.0,
        aim_.aimFrames, aim_.startErr,
        aim_.convergeMs >= 0 ? (std::string("举枪后 ") + std::to_string(static_cast<int>(aim_.convergeMs)) + " 毫秒收敛到 0.5°").c_str() : "没收敛到 0.5°",
        aim_.afterFrames ? aim_.afterSum / aim_.afterFrames : 0.0, aim_.afterMax, aim_.afterFrames, aim_.flagResets);
    events_.emplace_back(buf);

    // 逐帧记录落盘：一次锁定一段，前面带一行说明
    if (!aimTracePath_.empty() && !aimTrace_.empty()) {
        FILE* f = nullptr;
        if (_wfopen_s(&f, aimTracePath_.c_str(), L"a") == 0 && f) {
            fprintf(f, "# lock %d target %u type %016llX why %s samples %zu\n", ++aimLockSeq_, aim_.targetId,
                static_cast<unsigned long long>(aim_.targetType), why, aimTrace_.size());
            for (const AimSample& s : aimTrace_)
                fprintf(f, "%d,%.1f,%.2f,%.3f,%.3f,%.3f,%.2f,%u,%u,%.3f,%.3f,%.3f,%.4f,%.4f,%.4f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f\n",
                    aimLockSeq_, s.ms, s.fov, s.err, s.errRight, s.errUp, s.dist, s.aiming, s.flag,
                    s.camPos.x, s.camPos.y, s.camPos.z, s.camFwd.x, s.camFwd.y, s.camFwd.z,
                    s.target.x, s.target.y, s.target.z, s.npcPos.x, s.npcPos.y, s.npcPos.z);
            fclose(f);
        }
    }
    aimTrace_.clear();
}

void World::ReleaseAim()
{
    EndLock("关闭");
    DisarmMagic();
    aim_.targetId = 0;
    if (aim_.haveOrig && attached_ && proc_.CanWrite()) {
        proc_.WriteRaw(proc_.Base() + kAimReqRva, aim_.orig, sizeof(aim_.orig));
        aim_.haveOrig = false;
    }
    aimInfo_ = AimInfo{};
}

// 绊线雷当自瞄目标：位置来自拾取物扫描（每 0.5 秒），障碍判断和瞄准点来自玩家的瞄准跟踪器（游戏自己把绊线雷也登记在里面，
// 标志和敌人一样：bit1 在跟踪、bit0 看得见；条目 +0x00 是瞄准点，实测在炸弹 +0x130 上方 0.25 米，就是炸药罐）
void World::RefreshTrapTargets()
{
    trapTargets_.clear();
    for (const Pickup& pk : pickups_) {
        if (pk.kind != PickupKind::Trap)
            continue;
        Npc n{};
        n.handleNode = pk.record;
        n.id = pk.id;
        n.typeId = Sid("ProcessTripWire");
        n.rel = Relation::Enemy;
        n.pos = pk.pos;
        n.head = pk.vis != Vis::Unknown ? pk.aim : Vec3{ pk.pos.x, pk.pos.y + 0.25f, pk.pos.z };
        n.hasHead = true;
        n.vis = pk.vis;
        n.trap = true;
        const float dx = n.head.x - cam_.pos.x, dy = n.head.y - cam_.pos.y, dz = n.head.z - cam_.pos.z;
        n.dist = std::sqrt(dx * dx + dy * dy + dz * dz);
        // 当前锁着的那个每帧核对一次炸没炸（扫描 0.5 秒一轮，炸了以后别再拉镜头过去）
        if (n.id == aim_.targetId) {
            uint8_t det = 0;
            const uintptr_t obj = proc_.Read<uintptr_t>(n.handleNode + 8);
            if (!SaneAddr(obj) || proc_.Read<uint32_t>(obj + kProcId) != n.id || (proc_.ReadRaw(obj + kTripWireDetonated, &det, 1) && det))
                n.dead = true;
        }
        trapTargets_.push_back(n);
    }
}

void World::UpdateAim(const AimParams& p)
{
    UpdateShotProbe();
    if (p.traps)
        RefreshTrapTargets();
    else
        trapTargets_.clear();
    aimInfo_ = AimInfo{};
    const bool can = p.enabled && attached_ && versionOk_ && !dailyRun_ && cam_.valid && playerValid_;
    if (!can) {
        if (aim_.active || aim_.haveOrig)
            ReleaseAim();
        else
            DisarmMagic();
        return;
    }
    // 举枪时 FOV 会缩小：拿见过的最大值当基准
    baseFov_ = std::max(baseFov_, cam_.fovDeg);
    const bool aiming = cam_.fovDeg < baseFov_ - 1.0f;

    auto angleTo = [&](const Vec3& pt) { return AngleFromReticle(pt); };

    // 选目标：活着的敌人里离准星夹角最小的。
    // 已经交给引擎、玩家又举着枪的那个：只要还活着、还在距离内就一直留着，不按夹角丢——
    // 这时相机是引擎在转，夹角大说明引擎瞄的点和我们算的头不一样，丢了重锁只会让它来回甩
    const Npc* best = nullptr;
    float bestScore = 1e9f, bestAng = 0;
    const char* lost = "不在角色列表里";
    // 候选 = 角色 + 绊线雷
    std::vector<const Npc*> cands;
    cands.reserve(npcs_.size() + trapTargets_.size());
    for (const Npc& n : npcs_)
        cands.push_back(&n);
    for (const Npc& n : trapTargets_)
        cands.push_back(&n);
    for (const Npc* np : cands) {
        const Npc& n = *np;
        const bool cur = n.id == aim_.targetId;
        // 已经交给引擎的目标不要求我们自己读得到头：头的位置是引擎自己取的，我们的只用来选人和记数据
        // 松键后的尾巴：只跟原来那个目标，不看夹角、不看障碍标志（不举枪时游戏不一定还更新它）
        const bool tail = !p.camera;
        if (tail && !cur)
            continue;
        const bool held = cur && (aim_.active || tail);
        // 障碍判断只管「新锁谁」：游戏明确判定被挡住的不锁；已经锁着的人躲到掩体后不马上丢
        const bool blocked = p.visibleOnly && !held && n.vis == Vis::Occluded;
        const bool usable = n.rel == Relation::Enemy && !n.dead && !blocked && (n.hasHead || held) && n.handleNode && n.dist <= p.maxDist && n.dist >= 0.3f;
        if (cur && !usable)
            lost = n.dead ? (n.trap ? "绊线雷炸了" : "目标死了") : n.rel != Relation::Enemy ? "不再敌对" : !n.hasHead ? "头部关节读不到" : "超出距离";
        if (!usable)
            continue;
        const Vec3& pt = p.chest && (n.boneMask >> kChest & 1) ? n.bones[kChest] : n.head;
        const float ang = angleTo(pt);
        // 引擎正拉着镜头对准的那个（举枪中）：它的夹角不作数
        const bool engineHeld = cur && aim_.active && aiming;
        // 「离准星最近」时引擎持有的目标不换；「离人物最近」时要让更近的敌人能抢过去，所以继续往下比距离
        if (cur && (tail || (engineHeld && !p.nearestToPlayer))) {
            bestScore = -1.0f;
            bestAng = ang;
            best = &n;
            break;
        }
        if (!engineHeld && ang > (cur ? p.fovDeg * 2.0f : p.fovDeg)) {
            if (cur)
                lost = "夹角超出范围";
            continue;
        }
        float score;
        if (p.nearestToPlayer) {
            // 脚底到脚底的距离。已经锁着的打七折：别人要近三成以上才换，免得两个差不多远的来回跳
            const float ddx = n.pos.x - playerPos_.x, ddy = n.pos.y - playerPos_.y, ddz = n.pos.z - playerPos_.z;
            const float d = std::sqrt(ddx * ddx + ddy * ddy + ddz * ddz);
            score = cur ? d * 0.7f : d;
        } else {
            score = cur ? ang * 0.5f : ang;
        }
        if (score < bestScore) {
            bestScore = score;
            bestAng = ang;
            best = &n;
        }
    }

    const uint32_t want = best ? best->id : 0;
    if (want != aim_.targetId) {
        EndLock(want ? "换目标" : lost);
        aim_.targetId = want;
    }
    if (!best) {
        DisarmMagic();
        return;
    }

    const uintptr_t req = proc_.Base() + kAimReqRva;
    const ULONGLONG now = GetTickCount64();
    const Vec3& pt = p.chest && (best->boneMask >> kChest & 1) ? best->bones[kChest] : best->head;
    const float pos[4] = { pt.x, pt.y, pt.z, 1.0f };
    // 魔法子弹：不等镜头转到位，下一发直接朝目标飞。目标点得是真读到的关节，不拿估算的头去打
    const bool ptReal = p.chest && (best->boneMask >> kChest & 1) ? true : best->hasHead;
    magic_.aimChest = p.chest && (best->boneMask >> kChest & 1);
    UpdateMagic((p.magicBullet || p.silent) && ptReal, best, pt);
    if (!p.camera) {
        // 松键后的尾巴 / 只开了静默瞄准：镜头不拉，只改弹道
        // 开着自瞄时走到这里 = 松开瞄准键后的尾巴；没开自瞄 = 只开了静默瞄准
        EndLock(p.magicBullet ? "松开" : "静默瞄准");
        aimInfo_.targetId = aim_.targetId;
        aimInfo_.errDeg = bestAng;
        return;
    }
    if (!aim_.active) {
        if (now < aim_.reenableAt || !proc_.EnableWrite())
            return;
        if (!aim_.haveOrig)
            aim_.haveOrig = proc_.ReadRaw(req, aim_.orig, sizeof(aim_.orig));
        // 整个请求一次写好，最后才置启用位
        uint8_t body[kAimReqSize]{};
        const uint64_t attach = best->trap ? 0 : p.chest ? Sid("targChest") : Sid("targHead");
        const uint32_t unbound = 0x7FCCCCCC;
        const float ident[4] = { 0, 0, 0, 1 };
        // 弹簧强度：必须是负数才是「直接对准」。0 不是「不用弹簧」而是「弹簧软到完全不拉」——
        // 2026-12-08 第一版写的 0，实机 40 多次举枪没有一次收敛，就是这个原因（见 docs/findings.md 第 8 节）
        const float spring = -1.0f;
        // 绊线雷没有头部挂点：不给句柄，让引擎直接用下面的坐标
        if (!best->trap) {
            std::memcpy(body + 0x08, &best->handleNode, 8);
            std::memcpy(body + 0x10, &best->id, 4);
        }
        std::memcpy(body + 0x18, &attach, 8);
        body[0x20] = 1;                              // 句柄失效时退回下面的坐标
        std::memcpy(body + 0x30, &unbound, 4);       // BoundFrame：没绑刚体，世界坐标 = 本地坐标
        std::memcpy(body + 0x34, &unbound, 4);
        std::memcpy(body + 0x50, ident, 16);
        std::memcpy(body + 0x60, pos, 16);
        std::memcpy(body + 0x70, ident, 16);
        std::memcpy(body + 0x80, &spring, 4);
        std::memcpy(body + 0x84, &p.speed, 4);
        if (!proc_.WriteRaw(req + 8, body + 8, sizeof(body) - 8))
            return;
        const uint8_t one = 1;
        if (!proc_.Write(req, one))
            return;
        aim_.active = true;
        aim_.lockStart = now;
        aim_.targetType = best->typeId;
        aim_.startErr = bestAng;
        aim_.convergeMs = -1;
        aim_.aimFrames = aim_.afterFrames = aim_.flagResets = 0;
        aim_.afterSum = aim_.afterMax = 0;
    } else {
        proc_.WriteRaw(req + 0x60, pos, sizeof(pos)); // 备用坐标跟着更新
        if (proc_.Read<uint8_t>(req) != 1) {          // 启用位归引擎的设置系统管，被改回去就再写
            ++aim_.flagResets;
            const uint8_t one = 1;
            proc_.Write(req, one);
        }
    }

    // 统计：举枪以后多久收敛、收敛后还晃多少（验收「零抖动」用）
    if (aiming) {
        if (aim_.aimFrames++ == 0)
            aim_.lockStart = now; // 从举枪那一刻起算
        if (aim_.convergeMs < 0 && bestAng < 0.5f)
            aim_.convergeMs = static_cast<double>(now - aim_.lockStart);
        else if (aim_.convergeMs >= 0) {
            ++aim_.afterFrames;
            aim_.afterSum += bestAng;
            aim_.afterMax = std::max(aim_.afterMax, static_cast<double>(bestAng));
        }
    }
    if (aim_.active && aimTrace_.size() < 60000) {
        AimSample s{};
        s.ms = static_cast<float>(GetTickCount64() - aim_.lockStart);
        s.fov = cam_.fovDeg;
        s.err = AngleFromReticle(pt, &s.errRight, &s.errUp); // 相对准星（不是屏幕中心）：正 = 目标在准星右边 / 上面
        s.dist = best->dist;
        s.camPos = cam_.pos;
        s.camFwd = cam_.fwd;
        s.target = pt;
        s.npcPos = best->pos;
        s.aiming = aiming ? 1 : 0;
        s.flag = proc_.Read<uint8_t>(req);
        aimTrace_.push_back(s);
    }
    aimInfo_.locked = aim_.active;
    aimInfo_.targetId = aim_.targetId;
    aimInfo_.errDeg = bestAng;
    aimInfo_.aiming = aiming;
}

void World::MotionTrack::Feed(const Vec3& p, double now)
{
    const float dx = p.x - last.x, dy = p.y - last.y, dz = p.z - last.z;
    const float d2 = dx * dx + dy * dy + dz * dz;
    if (!have || d2 > 4.0f) { // 第一次，或者一下跳了 2 米以上（换了人 / 传送）
        have = true;
        last = p;
        lastAt = now;
        vel = Vec3{};
        period = 0;
        return;
    }
    const double dt = now - lastAt;
    if (d2 > 1e-10f) {
        if (dt > 0.002 && dt < 0.1) {
            const float k = static_cast<float>(0.5 / dt);
            vel.x = vel.x * 0.5f + dx * k;
            vel.y = vel.y * 0.5f + dy * k;
            vel.z = vel.z * 0.5f + dz * k;
            const float v2 = vel.x * vel.x + vel.y * vel.y + vel.z * vel.z;
            if (v2 > 144.0f) { // 12 米/秒封顶，防读到搬家中的脏数据
                const float s = 12.0f / std::sqrt(v2);
                vel.x *= s;
                vel.y *= s;
                vel.z *= s;
            }
            period = period > 0 ? period * 0.8 + dt * 0.2 : dt;
        } else {
            vel = Vec3{};
        }
        last = p;
        lastAt = now;
    } else if (dt > 0.1) {
        vel = Vec3{}; // 站住了，或者游戏暂停了
    }
}

// ScriptManager::Lookup(sid)（0x1356D60）：先查排序表，再查哈希表。返回符号指向的数据
uintptr_t World::ScriptLookup(uint64_t sid)
{
    const uintptr_t base = proc_.Base();
    const uintptr_t sorted = proc_.Read<uintptr_t>(base + kScriptSortedRva);
    if (SaneAddr(sorted)) {
        const uintptr_t ents = proc_.Read<uintptr_t>(sorted);
        const int32_t n = proc_.Read<int32_t>(sorted + 8);
        if (SaneAddr(ents) && n > 0 && n < 4000000) {
            int32_t lo = 0, hi = n;
            while (lo < hi) {
                const int32_t mid = lo + (hi - lo) / 2;
                if (proc_.Read<uint64_t>(ents + static_cast<uintptr_t>(mid) * 16) < sid)
                    lo = mid + 1;
                else
                    hi = mid;
            }
            if (lo < n && proc_.Read<uint64_t>(ents + static_cast<uintptr_t>(lo) * 16) == sid)
                return proc_.Read<uintptr_t>(ents + static_cast<uintptr_t>(lo) * 16 + 8);
        }
    }
    const uint32_t buckets = proc_.Read<uint32_t>(base + kScriptBucketCountRva);
    const uintptr_t table = proc_.Read<uintptr_t>(base + kScriptBucketsRva);
    if (!buckets || buckets > 0x1000000 || !SaneAddr(table))
        return 0;
    uintptr_t node = proc_.Read<uintptr_t>(table + static_cast<uintptr_t>(static_cast<uint32_t>(sid) % buckets) * 8);
    for (int hops = 0; SaneAddr(node) && hops < 256; ++hops) {
        if (proc_.Read<uint64_t>(node + 0x10) == sid)
            return proc_.Read<uintptr_t>(node + 0x18);
        node = proc_.Read<uintptr_t>(node);
    }
    return 0;
}

// 这把武器现在用的弹种：类型和弹速。照引擎自己的查法走一遍（0x1184EE0 → 0x1161AC0 / 0x1185160 → Lookup），结果留 1 秒
bool World::ResolveAmmo(uintptr_t weapon)
{
    const uint64_t wsid = proc_.Read<uint64_t>(weapon + kWeaponName);
    const uint64_t cur = proc_.Read<uint64_t>(weapon + kWeaponCurAmmo);
    const ULONGLONG now = GetTickCount64();
    if (wsid == magic_.weaponSid && cur == magic_.curAmmo && now - magic_.ammoAt < 1000)
        return magic_.ammoOk;
    magic_.weaponSid = wsid;
    magic_.curAmmo = cur;
    magic_.ammoAt = now;
    magic_.ammoOk = false;
    const char* why = "武器表里查不到";
    uint64_t ammo = 0;
    const uintptr_t table = proc_.Read<uintptr_t>(proc_.Base() + kWeaponTableRva);
    const int32_t count = SaneAddr(table) ? proc_.Read<int32_t>(table) : 0;
    if (wsid && count > 0 && count <= 4096) {
        const uintptr_t keys = proc_.Read<uintptr_t>(table + 8), ents = proc_.Read<uintptr_t>(table + 0x10);
        std::vector<uint64_t> k(static_cast<size_t>(count));
        if (SaneAddr(keys) && SaneAddr(ents) && proc_.ReadRaw(keys, k.data(), k.size() * 8)) {
            const auto it = std::lower_bound(k.begin(), k.end(), wsid);
            const uintptr_t entry = it != k.end() && *it == wsid ? proc_.Read<uintptr_t>(ents + static_cast<uintptr_t>(it - k.begin()) * 8) : 0;
            if (SaneAddr(entry)) {
                const uintptr_t direct = proc_.Read<uintptr_t>(entry + 0x28);
                if (SaneAddr(direct)) {
                    ammo = proc_.Read<uint64_t>(direct);
                } else {
                    const uintptr_t def = proc_.Read<uintptr_t>(entry + 0x10);
                    const uintptr_t list = SaneAddr(def) ? proc_.Read<uintptr_t>(def) : 0;
                    const int32_t n = SaneAddr(list) ? proc_.Read<int32_t>(list) : 0;
                    const uintptr_t arr = n > 0 && n <= 16 ? proc_.Read<uintptr_t>(list + 8) : 0;
                    uint64_t sids[16]{};
                    if (SaneAddr(arr) && proc_.ReadRaw(arr, sids, static_cast<size_t>(n) * 8)) {
                        ammo = sids[0];
                        for (int i = 0; i < n; ++i)
                            if (cur && sids[i] == cur)
                                ammo = cur;
                    }
                }
            }
        }
    }
    if (ammo) {
        why = "弹种定义查不到";
        const uintptr_t d = ScriptLookup(ammo);
        if (SaneAddr(d)) {
            magic_.projType = proc_.Read<uint64_t>(d + kAmmoProjType);
            magic_.speed = proc_.Read<float>(d + kAmmoSpeed);
            if (magic_.projType == Sid("ProjectileArrow"))
                why = "箭有下坠，不改";
            else if (wsid == Sid("flamethrower"))
                why = "喷火器不改";
            else if (!(magic_.speed >= 20.0f && magic_.speed <= 5000.0f))
                why = "弹速读出来不像话";
            else {
                why = "生效";
                magic_.ammoOk = true;
            }
        }
    }
    if (wsid != magic_.loggedWeapon || ammo != magic_.loggedAmmo) {
        magic_.loggedWeapon = wsid;
        magic_.loggedAmmo = ammo;
        char buf[240];
        snprintf(buf, sizeof(buf), "魔法子弹：武器 %016llX 弹种 %016llX 子弹类型 %016llX 弹速 %.0f → %s",
            static_cast<unsigned long long>(wsid), static_cast<unsigned long long>(ammo),
            static_cast<unsigned long long>(ammo ? magic_.projType : 0), static_cast<double>(ammo ? magic_.speed : 0.0f), why);
        events_.emplace_back(buf);
    }
    return magic_.ammoOk;
}

// 魔法子弹盯着同一个目标的这一段结束了（换目标 / 不锁了）：补上最后一发、写汇总
void World::FlushMagic()
{
    bool killed = false;
    int vis = 0;
    bool seen = false;
    for (const Npc& n : npcs_) {
        if (n.id == magic_.trackId) {
            killed = n.dead;
            vis = static_cast<int>(n.vis) % 3;
            seen = true;
            break;
        }
    }
    if (!seen) {
        for (const Npc& n : trapTargets_) {
            if (n.id == magic_.trackId) {
                killed = n.dead;
                vis = static_cast<int>(n.vis) % 3;
                seen = true;
                break;
            }
        }
        // 锁的是绊线雷、它已经不在列表里了 = 被打爆了
        if (!seen && magic_.trackIsTrap)
            killed = true;
    }
    // 一枪打死的时候目标先没了：最后那一发要在这里补算
    const magicipc::Shared* sh = hook_.Get();
    const long d = magic_.armed && sh ? sh->shots - magic_.seenShots : 0;
    if (d > 0) {
        magic_.shots += static_cast<int>(d);
        magic_.seenShots += d;
        if (killed) {
            ++magic_.hits;
            ++magic_.hitVis[vis];
        }
    } else if (magic_.pending && killed) {
        ++magic_.hits;
        ++magic_.hitVis[vis];
    }
    const int* lv = magic_.lockVis;
    const int* hv = magic_.hitVis;
    char buf[320];
    if (magic_.shots > 0) {
        snprintf(buf, sizeof(buf), "魔法子弹：目标 %u 身上改了 %d 发的弹道，其中 %d 发之后目标掉血 / 死亡（弹速 %.0f，%s，游戏线程改向）%s",
            magic_.trackId, magic_.shots, magic_.hits, static_cast<double>(magic_.speed), magic_.projType ? "有飞行时间" : "开火当帧结算",
            killed ? "，目标已死" : "");
        events_.emplace_back(buf);
    }
    if (lv[0] + lv[1] + lv[2] > 0) {
        snprintf(buf, sizeof(buf), "障碍判断核对：目标 %u 锁定期间被标成 看得见 %d 帧 / 被挡 %d 帧 / 没跟踪 %d 帧；掉血那一刻 看得见 %d 次 / 被挡 %d 次 / 没跟踪 %d 次",
            magic_.trackId, lv[1], lv[2], lv[0], hv[1], hv[2], hv[0]);
        events_.emplace_back(buf);
    }
    for (int i = 0; i < 3; ++i)
        magic_.lockVis[i] = magic_.hitVis[i] = 0;
    magic_.shots = magic_.hits = 0;
    magic_.pending = false;
}

void World::DisarmMagic()
{
    if (magic_.trackId)
        FlushMagic();
    // 只是告诉 DLL「别改了」：写的是我们自己的共享内存，不碰游戏对象
    if (magic_.armed)
        if (magicipc::Shared* sh = hook_.Get())
            magicipc::Publish(sh, magicipc::Request{});
    magic_.armed = false;
    magic_.id = 0;
    magic_.trackId = 0;
}

// 弹道核对（2026-12-09，查栓动步枪打不中）：DLL 记下游戏最后实际用的起点和方向，
// 这里算「瞄点离弹道多远」（方向对不对）和「子弹飞到时目标离弹道多远」（预判对不对），再看之后 0.6 秒内掉没掉血
void World::StartShotProbe(const magicipc::Shared* sh)
{
    if (magic_.probe.active)
        UpdateShotProbe(); // 上一发还没写，先按现在的情况写掉
    const magicipc::Shared::Shot s = sh->lastShot;
    auto& pr = magic_.probe;
    pr = {};
    static const double inv = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return 1.0 / static_cast<double>(f.QuadPart);
    }();
    float dl = std::sqrt(s.finalDir[0] * s.finalDir[0] + s.finalDir[1] * s.finalDir[1] + s.finalDir[2] * s.finalDir[2]);
    if (!(dl > 0.5f && dl < 1.5f))
        return;
    for (int i = 0; i < 3; ++i) {
        pr.start[i] = s.finalStart[i];
        pr.dir[i] = s.finalDir[i] / dl;
    }
    const float ax = s.aimPoint[0] - pr.start[0], ay = s.aimPoint[1] - pr.start[1], az = s.aimPoint[2] - pr.start[2];
    const float along = ax * pr.dir[0] + ay * pr.dir[1] + az * pr.dir[2];
    const float px = ax - along * pr.dir[0], py = ay - along * pr.dir[1], pz = az - along * pr.dir[2];
    pr.aimMiss = std::sqrt(px * px + py * py + pz * pz);
    pr.dist = along;
    pr.shotAt = static_cast<double>(s.qpc) * inv;
    pr.arriveAt = pr.shotAt + (magic_.projType != 0 && magic_.speed > 1.0f ? along / magic_.speed : 0.0);
    pr.target = magic_.trackId;
    pr.chest = magic_.aimChest;
    for (const Npc& n : npcs_)
        if (n.id == pr.target) {
            pr.startHealth = n.hasHealth ? n.health : -1;
            pr.startH = pr.chest && (n.boneMask >> kChest & 1) ? n.bones[kChest] : n.head;
        }
    pr.active = true;
}

void World::UpdateShotProbe()
{
    auto& pr = magic_.probe;
    if (!pr.active)
        return;
    const double now = NowSec();
    const Npc* t = nullptr;
    for (const Npc& n : npcs_)
        if (n.id == pr.target)
            t = &n;
    if (t) {
        const Vec3 h = pr.chest && (t->boneMask >> kChest & 1) ? t->bones[kChest] : t->head;
        if (!pr.arrived && t->dead) {
            pr.arrived = true; // 已经死了：头会被布娃娃甩开，量出来没意义
        } else if (!pr.arrived && now >= pr.arriveAt) {
            // 子弹到达那一刻目标在哪：在上一帧和这一帧之间插值
            Vec3 at = h;
            if (pr.havePrev && now > pr.prevAt && pr.arriveAt > pr.prevAt) {
                const float k = static_cast<float>((pr.arriveAt - pr.prevAt) / (now - pr.prevAt));
                at = Vec3{ pr.prevH.x + (h.x - pr.prevH.x) * k, pr.prevH.y + (h.y - pr.prevH.y) * k, pr.prevH.z + (h.z - pr.prevH.z) * k };
            }
            const float ax = at.x - pr.start[0], ay = at.y - pr.start[1], az = at.z - pr.start[2];
            const float along = ax * pr.dir[0] + ay * pr.dir[1] + az * pr.dir[2];
            const float px = ax - along * pr.dir[0], py = ay - along * pr.dir[1], pz = az - along * pr.dir[2];
            pr.headMiss = std::sqrt(px * px + py * py + pz * pz);
            const float mx = at.x - pr.startH.x, my = at.y - pr.startH.y, mz = at.z - pr.startH.z;
            pr.moveFromStart = std::sqrt(mx * mx + my * my + mz * mz);
            pr.arrived = true;
        }
        if (t->dead || (pr.startHealth >= 0 && t->hasHealth && t->health < pr.startHealth))
            pr.dropped = true;
        pr.prevH = h;
        pr.prevAt = now;
        pr.havePrev = true;
    }
    if (t && now - pr.shotAt < 0.6)
        return;
    char buf[320];
    snprintf(buf, sizeof(buf), "弹道核对：目标 %u（%s）距离 %.1f 米、%s %.0f 毫秒｜瞄点离弹道 %.1f 厘米｜子弹到时%s离弹道 %s 厘米（期间移动 %.0f 厘米）｜之后掉血：%s",
        pr.target, pr.chest ? "胸口" : "头", static_cast<double>(pr.dist), magic_.projType ? "飞行" : "当帧结算", (pr.arriveAt - pr.shotAt) * 1000.0,
        static_cast<double>(pr.aimMiss * 100.0f), pr.chest ? "胸口" : "头",
        pr.headMiss >= 0 ? std::to_string(static_cast<int>(pr.headMiss * 100.0f + 0.5f)).c_str() : "?", static_cast<double>(pr.moveFromStart * 100.0f),
        pr.dropped ? "是" : (t ? "否" : "目标没了"));
    events_.emplace_back(buf);
    pr.active = false;
}

// 魔法子弹 / 静默瞄准。2026-12-09 起不再从外面写武器对象（对象会搬家，写偏过一次把游戏写崩了，见 findings 第 12 节）：
// 只把目标点、目标速度、弹速放进共享内存，由注入的 DLL 在开枪那一刻、在游戏线程上改这一发的方向
void World::UpdateMagic(bool want, const Npc* target, const Vec3& pt)
{
    const double now = NowSec();
    if (!want || !target || !SaneAddr(playerAddr_)) {
        DisarmMagic();
        return;
    }
    // 当前武器：开火控制器里的句柄（只读）
    uint32_t id = 0;
    uintptr_t weapon = 0;
    const uintptr_t fc = proc_.Read<uintptr_t>(playerAddr_ + kPlayerFireCtrl);
    if (SaneAddr(fc)) {
        const uintptr_t node = proc_.Read<uintptr_t>(fc + kFireCtrlWeapon);
        id = proc_.Read<uint32_t>(fc + kFireCtrlWeapon + 8);
        if (SaneAddr(node) && id) {
            const uintptr_t w = proc_.Read<uintptr_t>(node + 8);
            if (SaneAddr(w) && proc_.Read<uint32_t>(w + kProcId) == id)
                weapon = w;
        }
    }
    if (!weapon || !ResolveAmmo(weapon)) {
        DisarmMagic();
        return;
    }
    magicipc::Shared* sh = hook_.Ensure(proc_.Pid(), events_);
    if (!sh) {
        DisarmMagic();
        return;
    }
    if (magic_.armed && magic_.id != id)
        DisarmMagic(); // 换枪了

    if (magic_.trackId != target->id) {
        if (magic_.trackId)
            FlushMagic();
        magic_.trackId = target->id;
        magic_.trackIsTrap = target->trap;
        magic_.target = MotionTrack{};
        magic_.lastHealth = -1;
    }
    magic_.target.Feed(pt, now);
    ++magic_.lockVis[static_cast<int>(target->vis) % 3];

    // 记数据：上一发之后目标掉没掉血
    const int health = target->hasHealth ? static_cast<int>(target->health) : -1;
    if (magic_.pending) {
        if (target->id == magic_.pendingTarget && health >= 0 && magic_.pendingHealth >= 0 && health < magic_.pendingHealth) {
            ++magic_.hits;
            ++magic_.hitVis[static_cast<int>(target->vis) % 3];
            magic_.pending = false;
        } else if (now - magic_.pendingAt > 0.25) {
            magic_.pending = false;
        }
    }
    // DLL 的累计发数涨了 = 这把枪刚开了一发、方向被改了
    const long shots = sh->shots;
    if (magic_.armed && shots > magic_.seenShots) {
        magic_.shots += static_cast<int>(shots - magic_.seenShots);
        magic_.pending = true;
        magic_.pendingAt = now;
        magic_.pendingTarget = target->id;
        magic_.pendingHealth = magic_.lastHealth;
    }
    magic_.seenShots = shots;
    magic_.lastHealth = health;
    if (sh->lastShotSeq != magic_.seenShotSeq) {
        magic_.seenShotSeq = sh->lastShotSeq;
        StartShotProbe(sh);
    }

    LARGE_INTEGER qpc;
    QueryPerformanceCounter(&qpc);
    const MotionTrack& tt = magic_.target;
    magicipc::Request r;
    r.weaponId = id;
    r.trackId = target->id;
    r.target[0] = pt.x;
    r.target[1] = pt.y;
    r.target[2] = pt.z;
    r.vel[0] = tt.vel.x;
    r.vel[1] = tt.vel.y;
    r.vel[2] = tt.vel.z;
    r.speed = magic_.speed;
    r.maxFlight = magic_.projType != 0 ? 0.5f : 0.0f;
    r.sampleQpc = qpc.QuadPart;
    r.heartbeatQpc = qpc.QuadPart;
    magicipc::Publish(sh, r);
    magic_.armed = true;
    magic_.id = id;
}

static const char* ItemLabel(uint64_t sid)
{
    switch (sid) {
    case Sid("rag"): return "布料";
    case Sid("alcohol"): return "酒精";
    case Sid("canister"): return "容器";
    case Sid("blade"): return "刀片";
    case Sid("binding"): return "捆绑物";
    case Sid("explosive"): return "爆炸物";
    case Sid("bottle"): return "瓶子";
    case Sid("brick"): return "砖块";
    case Sid("parts"): return "零件";
    case Sid("player-upgrade-supplements"): return "补给品";
    default: return nullptr;
    }
}

// 武器表里所有武器用到的弹种，用来把「物品编号是某种弹药」的拾取物认出来
void World::BuildAmmoSet()
{
    const uintptr_t table = proc_.Read<uintptr_t>(proc_.Base() + kWeaponTableRva);
    if (table == ammoTable_ && !ammoSids_.empty())
        return;
    ammoTable_ = table;
    ammoSids_.clear();
    const int32_t count = SaneAddr(table) ? proc_.Read<int32_t>(table) : 0;
    if (count <= 0 || count > 4096)
        return;
    const uintptr_t ents = proc_.Read<uintptr_t>(table + 0x10);
    std::vector<uintptr_t> entries(static_cast<size_t>(count));
    if (!SaneAddr(ents) || !proc_.ReadRaw(ents, entries.data(), entries.size() * 8))
        return;
    for (const uintptr_t entry : entries) {
        uint64_t hdr[6]{}; // +0x10 武器定义，+0x28 直接指定的弹种
        if (!SaneAddr(entry) || !proc_.ReadRaw(entry, hdr, sizeof(hdr)))
            continue;
        if (SaneAddr(hdr[5])) {
            const uint64_t s = proc_.Read<uint64_t>(hdr[5]);
            if (s)
                ammoSids_.push_back(s);
        }
        const uintptr_t list = SaneAddr(hdr[2]) ? proc_.Read<uintptr_t>(hdr[2]) : 0;
        if (!SaneAddr(list))
            continue;
        const int32_t n = proc_.Read<int32_t>(list);
        const uintptr_t arr = n > 0 && n <= 16 ? proc_.Read<uintptr_t>(list + 8) : 0;
        uint64_t sids[16]{};
        if (SaneAddr(arr) && proc_.ReadRaw(arr, sids, static_cast<size_t>(n) * 8))
            for (int i = 0; i < n; ++i)
                if (sids[i])
                    ammoSids_.push_back(sids[i]);
    }
    std::sort(ammoSids_.begin(), ammoSids_.end());
    ammoSids_.erase(std::unique(ammoSids_.begin(), ammoSids_.end()), ammoSids_.end());
}

// 绊线的形状：按名字找骨架里的 stake、tripWire_a..i、stake1，读它们的世界坐标（关节缓存的格式见 findings 第 6 节）
void World::ReadTrapWire(uintptr_t obj, Pickup& pk)
{
    static constexpr uint64_t kNames[kTrapWirePts] = {
        Sid("stake"), Sid("tripWire_a"), Sid("tripWire_b"), Sid("tripWire_c"), Sid("tripWire_d"), Sid("tripWire_e"),
        Sid("tripWire_f"), Sid("tripWire_g"), Sid("tripWire_h"), Sid("tripWire_i"), Sid("stake1"),
    };
    pk.wireCount = 0;
    const uintptr_t anim = proc_.Read<uintptr_t>(obj + 0x1C0);
    if (!SaneAddr(anim))
        return;
    const uintptr_t skel = proc_.Read<uintptr_t>(anim + 0x28);
    const uintptr_t arr = proc_.Read<uintptr_t>(anim + 0x40 + 0xA8);
    const uint32_t n = SaneAddr(skel) ? proc_.Read<uint32_t>(skel + 0x48) : 0;
    const uintptr_t tab = SaneAddr(skel) ? proc_.Read<uintptr_t>(skel + 0x68) : 0;
    if (!SaneAddr(arr) || !SaneAddr(tab) || n == 0 || n > 64)
        return;
    uint64_t names[64][2];
    float joints[64][8];
    if (!proc_.ReadRaw(tab, names, n * 16) || !proc_.ReadRaw(arr, joints, n * 32))
        return;
    for (uint64_t want : kNames) {
        for (uint32_t i = 0; i < n; ++i) {
            if (names[i][0] != want)
                continue;
            const Vec3 v{ joints[i][0], joints[i][1], joints[i][2] };
            const float dx = v.x - pk.pos.x, dy = v.y - pk.pos.y, dz = v.z - pk.pos.z;
            if (Finite(v) && dx * dx + dy * dy + dz * dz < 100.0f)
                pk.wire[pk.wireCount++] = v;
            break;
        }
    }
}

// 绊线雷看不看得见：游戏把它们也登记在玩家的瞄准跟踪器里，标志和敌人一样（bit1 在跟踪、bit0 看得见）
void World::UpdateTrapVis()
{
    bool any = false;
    for (Pickup& pk : pickups_)
        if (pk.kind == PickupKind::Trap) {
            pk.vis = Vis::Unknown;
            any = true;
        }
    if (!any || !SaneAddr(targeting_))
        return;
    const int32_t count = proc_.Read<int32_t>(targeting_ + kTrackCount);
    if (count <= 0 || count > kTrackMaxEntries)
        return;
    trapTrack_.resize(static_cast<size_t>(count) * kTrackEntrySize);
    if (!proc_.ReadRaw(targeting_, trapTrack_.data(), trapTrack_.size()))
        return;
    for (int i = 0; i < count; ++i) {
        const uint8_t* e = trapTrack_.data() + static_cast<size_t>(i) * kTrackEntrySize;
        const uint8_t flags = e[0x94];
        if (!(flags & 2))
            continue;
        const uintptr_t node = At<uintptr_t>(e, 0x18);
        const uint32_t id = At<uint32_t>(e, 0x20);
        for (Pickup& pk : pickups_) {
            if (pk.kind != PickupKind::Trap || pk.id != id || pk.record != node)
                continue;
            pk.vis = flags & 1 ? Vis::Visible : Vis::Occluded;
            const Vec3 at = At<Vec3>(e, 0x00);
            const float dx = at.x - pk.pos.x, dy = at.y - pk.pos.y, dz = at.z - pk.pos.z;
            pk.aim = Finite(at) && dx * dx + dy * dy + dz * dz < 1.0f ? at : Vec3{ pk.pos.x, pk.pos.y + 0.25f, pk.pos.z };
            break;
        }
    }
}

// 游戏的本地化文字：从安装目录的 core.psarc 里读 text2/chs.common（读不到依次试繁体、英文）。每个游戏进程只试一次
void World::LoadText()
{
    if (textPid_ == proc_.Pid())
        return;
    textPid_ = proc_.Pid();
    text_.clear();
    wchar_t exe[MAX_PATH];
    DWORD len = MAX_PATH;
    if (!QueryFullProcessImageNameW(proc_.Handle(), 0, exe, &len)) {
        events_.emplace_back("收藏品名字：拿不到游戏路径，只显示代号");
        return;
    }
    std::wstring core(exe, len);
    core = core.substr(0, core.find_last_of(L"\\/") + 1) + L"build\\pc\\main\\core.psarc";
    std::string err;
    for (const char* lang : { "chs", "chi", "eng" }) {
        const auto t0 = std::chrono::steady_clock::now();
        if (textdb::LoadCommon(core, lang, text_, err)) {
            char buf[160];
            snprintf(buf, sizeof(buf), "收藏品名字：读了游戏的 %s 文字表，%zu 条，用时 %.0f 毫秒", lang, text_.size(),
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
            events_.emplace_back(buf);
            return;
        }
    }
    events_.emplace_back("收藏品名字：读不了游戏的文字表（" + err + "），只显示代号");
}

// 收藏品定义表：代号字符串 → 哈希。表是全局的，换关卡才可能变：指针变了或者 30 秒到了再重读
void World::BuildTreasureSet()
{
    const ULONGLONG now = GetTickCount64();
    const uintptr_t root = proc_.Read<uintptr_t>(proc_.Base() + kTreasureRootRva);
    const uintptr_t table = SaneAddr(root) ? proc_.Read<uintptr_t>(root + kTreasureTableOff) : 0;
    LoadText();
    if (table == treasureTable_ && now - treasureAt_ < 30000)
        return;
    treasureTable_ = table;
    treasureAt_ = now;
    treasureCodes_.clear();
    const int32_t n = SaneAddr(table) ? proc_.Read<int32_t>(table) : 0;
    const uintptr_t ents = n > 0 && n <= 4096 ? proc_.Read<uintptr_t>(table + 8) : 0;
    if (!SaneAddr(ents))
        return;
    std::vector<uint8_t> buf(static_cast<size_t>(n) * kTreasureEntrySize);
    if (!proc_.ReadRaw(ents, buf.data(), buf.size()))
        return;
    for (int32_t i = 0; i < n; ++i) {
        const uintptr_t sp = At<uintptr_t>(buf.data() + static_cast<size_t>(i) * kTreasureEntrySize, 0x30);
        char s[96]{};
        if (!SaneAddr(sp) || !proc_.ReadRaw(sp, s, sizeof(s) - 1))
            continue;
        s[sizeof(s) - 1] = 0;
        // 表里混着通用模型名（实测有 invisible-cube，场景里几十个隐形碰撞盒都用它），这种不算
        if (std::strlen(s) < 3 || std::strncmp(s, "invis", 5) == 0)
            continue;
        treasureCodes_.emplace(Sid(s), TreasureInfo{ s, At<uint64_t>(buf.data() + static_cast<size_t>(i) * kTreasureEntrySize, 0x08) });
    }
}

void FormatSafeCode(int code, char* out, size_t n)
{
    if (code >= 0 && code < 1000000)
        snprintf(out, n, "%02d-%02d-%02d", code / 10000, code / 100 % 100, code % 100);
    else
        snprintf(out, n, "%d", code);
}

// 保险柜密码：刷出点标签表里 kSafeCodeTag 那条（int32）。不是保险柜返回 -1
int World::ReadSafeCode(uintptr_t obj)
{
    const uintptr_t sp = proc_.Read<uintptr_t>(obj + kProcSpawner);
    if (!SaneAddr(sp))
        return -1;
    struct {
        uintptr_t list;
        uint32_t count;
    } h{};
    if (!proc_.ReadRaw(sp + 0xB8, &h, 12) || h.list != sp + 0xC8 || h.count == 0 || h.count > 256)
        return -1;
    uint64_t tags[512];
    if (!proc_.ReadRaw(h.list, tags, h.count * 16))
        return -1;
    for (uint32_t i = 0; i < h.count; ++i) {
        if (tags[i * 2] != kSafeCodeTag)
            continue;
        struct {
            uint16_t type;
            uint16_t size;
            uint32_t pad;
            uintptr_t data;
        } v{};
        if (!SaneAddr(tags[i * 2 + 1]) || !proc_.ReadRaw(tags[i * 2 + 1], &v, sizeof(v)) || v.type != 1 || !SaneAddr(v.data))
            return -1;
        const int32_t code = proc_.Read<int32_t>(v.data);
        return code >= 0 ? code : -1;
    }
    return -1;
}

// 对象里指向自己脚本实例的指针（实例 +0x18 = 脚本名）。实测 ConversationPiece 在 +0x220，这里按名字找，不写死偏移
uintptr_t World::FindScript(uintptr_t obj, uint64_t name)
{
    uintptr_t q[0x80];
    if (!proc_.ReadRaw(obj, q, sizeof(q)))
        return 0;
    for (uintptr_t a : q)
        if (SaneAddr(a) && (a & 7) == 0 && proc_.Read<uint64_t>(a + kScriptName) == name)
            return a;
    return 0;
}

namespace {
const char* SafeStateName(uint64_t s)
{
    switch (s) {
    case Sid("setup"): return "setup";
    case Sid("wait-interact"): return "wait-interact（等互动）";
    case Sid("move-to"): return "move-to（走到柜前）";
    case Sid("input-number"): return "input-number（转密码盘）";
    case Sid("check-inventory"): return "check-inventory";
    case Sid("open"): return "open（打开）";
    case Sid("complete"): return "complete（已打开）";
    case Sid("already-complete"): return "already-complete（以前开过）";
    case Sid("fail"): return "fail";
    case Sid("early-exit"): return "early-exit（中途退出）";
    case Sid("play-idle"): return "play-idle";
    case Sid("no-know-code"): return "no-know-code";
    case Sid("attacked-out"): return "attacked-out（被打断）";
    default: return "未知";
    }
}
} // namespace

// 每帧：4 米内的保险柜读脚本状态，转密码盘（input-number）时标成 active，画面上方显示密码
void World::UpdateSafes()
{
    bool any = false, nearby = false;
    for (Pickup& pk : pickups_) {
        if (pk.kind != PickupKind::Safe)
            continue;
        pk.active = false;
        const float dx = pk.pos.x - playerPos_.x, dy = pk.pos.y - playerPos_.y, dz = pk.pos.z - playerPos_.z;
        const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (d > 4.0f)
            continue;
        nearby = true;
        uint64_t state = 0;
        if (pk.script && proc_.Read<uint64_t>(pk.script + kScriptName) == Sid("ss-tumbler-safe"))
            state = proc_.Read<uint64_t>(pk.script + kScriptState);
        // 找不到脚本实例就按距离：互动时人贴着柜子（实测 0.8 米）
        pk.active = state ? state == Sid("input-number") : d < 1.5f;
        char code[24];
        FormatSafeCode(pk.code, code, sizeof(code));
        if (state && state != safeState_) {
            safeState_ = state;
            char buf[160];
            snprintf(buf, sizeof(buf), "保险柜 %s：脚本状态 %s（%.1f 米）", code, SafeStateName(state), static_cast<double>(d));
            events_.emplace_back(buf);
        }
        if (pk.active) {
            any = true;
            if (safeShown_ != pk.id) {
                safeShown_ = pk.id;
                char buf[160];
                snprintf(buf, sizeof(buf), "保险柜密码：显示 %s（%s）", code, state ? "脚本在转密码盘" : "没找到脚本实例，按距离");
                events_.emplace_back(buf);
            }
        }
    }
    if (!any)
        safeShown_ = 0;
    if (!nearby)
        safeState_ = 0;
}

void World::ScanPickups(bool collectibles, bool supplies, bool traps, bool interacts, bool safes)
{
    std::vector<Pickup> found;
    const uintptr_t node = proc_.Read<uintptr_t>(proc_.Base() + kPlayerHandleRva);
    if (!SaneAddr(node)) {
        pickups_.clear();
        return;
    }
    BuildAmmoSet();
    BuildTreasureSet();
    // 表没有现成的头可读：以玩家句柄节点为准，前后各看 1 MB（实测有效记录跨 240 KB）
    constexpr size_t kWin = 0x100000;
    constexpr size_t kChunkRecs = 682;
    constexpr size_t kChunk = kChunkRecs * kProcRecordSize;
    const uintptr_t start = node - (kWin / kProcRecordSize) * kProcRecordSize;
    recBuf_.resize(kChunk);
    std::unordered_map<uintptr_t, RecInfo> next;
    next.reserve(recCache_.size() + 64);
    ++pickupScanSeq_;
    for (uintptr_t base = start; base < node + kWin; base += kChunk) {
        if (!proc_.ReadRaw(base, recBuf_.data(), kChunk))
            continue;
        for (size_t k = 0; k < kChunkRecs; ++k) {
            const uint8_t* r = recBuf_.data() + k * kProcRecordSize;
            const uintptr_t p0 = At<uintptr_t>(r, 0), p8 = At<uintptr_t>(r, 8);
            if (!p8 || p0 != p8 || !SaneAddr(p8))
                continue;
            const uintptr_t rec = base + k * kProcRecordSize;
            RecInfo info{};
            const auto it = recCache_.find(rec);
            // 同一条记录、同一个地址也可能已经换成别的对象了：每轮重认十分之一
            const bool recheck = (rec / kProcRecordSize + pickupScanSeq_) % 10 == 0;
            if (it != recCache_.end() && it->second.ptr == p8 && !recheck) {
                info = it->second;
            } else {
                uint8_t head[kProcArt + 8];
                info.ptr = p8;
                if (proc_.ReadRaw(p8, head, sizeof(head)) && At<uintptr_t>(head, kProcRecordBack) == rec) {
                    info.type = At<uint64_t>(head, kProcTypeId);
                    info.id = At<uint32_t>(head, kProcId);
                    info.art = At<uint64_t>(head, kProcArt);
                    if (info.type == Sid("ConversationPiece")) {
                        info.safeCode = ReadSafeCode(p8);
                        if (info.safeCode >= 0)
                            info.script = FindScript(p8, Sid("ss-tumbler-safe"));
                    }
                }
            }
            next.emplace(rec, info);
            PickupKind kind;
            switch (info.type) {
            case Sid("ItemPickup"): kind = PickupKind::Supply; break;
            case Sid("HiddenTreasure"): kind = PickupKind::Collectible; break;
            case Sid("JournalTreasure"): kind = PickupKind::Journal; break;
            case Sid("UpgradeManualPickup"): kind = PickupKind::Manual; break;
            case Sid("OpenableObject"): kind = PickupKind::Container; break;
            case Sid("ProcessTripWire"): kind = PickupKind::Trap; break;
            // 找路用的交互点：门、钻缝、梯子、绳子、托举点（2026-12-10，用户常迷路）
            case Sid("AnalogDoor"):
            case Sid("DoorwayProcess"):
            case Sid("SqueezeThrough"):
            case Sid("BackgroundLadder"):
            case Sid("CarryRope"):
            case Sid("ProcessRopeCoil"):
            case Sid("ProcessRopeCoilCheap"):
            case Sid("WallRope"):
            case Sid("ProcessShimmyRope"):
            case Sid("BuddyBoost"):
                kind = PickupKind::Interact;
                break;
            default:
                // 别的类型（多数是 ConversationPiece）：保险柜，或者模型名是收藏品代号的
                if (info.safeCode >= 0) {
                    kind = PickupKind::Safe;
                    break;
                }
                if (!info.art || !treasureCodes_.count(info.art))
                    continue;
                kind = PickupKind::Collectible;
                break;
            }
            if (kind == PickupKind::Safe ? !safes : kind == PickupKind::Interact ? !interacts : kind == PickupKind::Trap ? !traps : kind == PickupKind::Supply || kind == PickupKind::Container ? !supplies : !collectibles)
                continue;
            Pickup pk{};
            pk.record = rec;
            pk.id = info.id;
            pk.kind = kind;
            pk.pos = proc_.Read<Vec3>(p8 + kProcPos);
            if (!std::isfinite(pk.pos.x) || !std::isfinite(pk.pos.y) || !std::isfinite(pk.pos.z)
                || (pk.pos.x == 0.0f && pk.pos.y == 0.0f && pk.pos.z == 0.0f))
                continue;
            if (kind == PickupKind::Interact) {
                switch (info.type) {
                case Sid("AnalogDoor"):
                case Sid("DoorwayProcess"): pk.label = "门"; break;
                case Sid("SqueezeThrough"): pk.label = "钻缝"; break;
                case Sid("BackgroundLadder"): pk.label = "梯子"; break;
                case Sid("BuddyBoost"): pk.label = "托举点"; break;
                default: pk.label = "绳子"; break;
                }
                pk.known = true;
            } else if (kind == PickupKind::Safe) {
                pk.code = info.safeCode;
                pk.script = info.script;
                pk.label = "保险柜";
                pk.known = true;
            } else if (kind == PickupKind::Trap) {
                // 炸过的不画
                uint8_t det = 1;
                if (!proc_.ReadRaw(p8 + kTripWireDetonated, &det, 1) || det)
                    continue;
                ReadTrapWire(p8, pk);
                pk.label = "绊线雷";
                pk.known = true;
            } else if (kind == PickupKind::Container) {
                // 只标「没开过、里面登记了东西、东西还没生成出来」的
                uint8_t c[0x128]; // 对象的 +0x600 起
                if (!proc_.ReadRaw(p8 + 0x600, c, sizeof(c)))
                    continue;
                const uint64_t loot = At<uint64_t>(c, 0x20);
                if (!loot || loot == Sid("*none*") || c[0xE0] != 0 || At<uintptr_t>(c, 0xE8))
                    continue;
                pk.item = At<uint64_t>(c, 0x120);
                const char* inner = ItemLabel(pk.item);
                pk.label = inner ? inner : "未开的容器";
                pk.known = inner != nullptr;
            } else if (kind == PickupKind::Supply) {
                struct {
                    uint64_t item;
                    int32_t amount;
                    int32_t pad;
                } it2{};
                // 物品编号是 0 的是还没摆好的（切场景时短暂出现），不画
                if (!proc_.ReadRaw(p8 + kPickupItemId, &it2, sizeof(it2)) || !it2.item)
                    continue;
                pk.item = it2.item;
                pk.amount = it2.amount;
                pk.label = ItemLabel(it2.item);
                pk.known = pk.label != nullptr;
                if (!pk.label) {
                    if (std::binary_search(ammoSids_.begin(), ammoSids_.end(), it2.item)) {
                        pk.kind = PickupKind::Ammo;
                        pk.label = "弹药";
                    } else {
                        pk.label = "物资";
                    }
                }
            } else {
                pk.label = kind == PickupKind::Collectible ? "收藏品" : kind == PickupKind::Journal ? "日记条目" : "训练手册";
                const auto tc = treasureCodes_.find(info.art);
                if (tc != treasureCodes_.end()) {
                    const std::string& c = tc->second.code;
                    const auto tx = text_.find(tc->second.textKey);
                    pk.name = tx != text_.end() && !tx->second.empty() ? tx->second : c; // 游戏里显示的名字，读不到就用代号
                    pk.known = true;
                    pk.label = c.rfind("card-", 0) == 0 ? "交易卡" : c.rfind("coin-", 0) == 0 ? "硬币" : c.rfind("manual-", 0) == 0 ? "训练手册" : pk.label;
                    if (kind == PickupKind::Collectible && pk.label == std::string("收藏品"))
                        pk.label = "文物";
                }
            }
            found.push_back(pk);
        }
    }
    recCache_.swap(next);
    pickups_.swap(found);
    collectibleCount_ = 0;
    for (const Pickup& pk : pickups_)
        if (pk.kind == PickupKind::Collectible || pk.kind == PickupKind::Journal || pk.kind == PickupKind::Manual)
            ++collectibleCount_;
}

void World::UpdatePickups(bool collectibles, bool supplies, bool traps, bool interacts, bool safes)
{
    if (!(collectibles || supplies || traps || interacts || safes) || !attached_ || !versionOk_ || dailyRun_ || !playerValid_ || !cam_.valid) {
        pickups_.clear();
        collectibleCount_ = 0;
        return;
    }
    const ULONGLONG now = GetTickCount64();
    if (now - lastPickupScan_ >= 500) {
        lastPickupScan_ = now;
        const auto t0 = std::chrono::steady_clock::now();
        ScanPickups(collectibles, supplies, traps, interacts, safes);
        pickupScanMs_ = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    }
    for (Pickup& pk : pickups_) {
        const float dx = pk.pos.x - cam_.pos.x, dy = pk.pos.y - cam_.pos.y, dz = pk.pos.z - cam_.pos.z;
        pk.dist = std::sqrt(dx * dx + dy * dy + dz * dz);
    }
    UpdateSafes();
    UpdateTrapVis();
}

float World::AngleFromReticle(const Vec3& p, float* right, float* up) const
{
    // 在归一化屏幕坐标里量：目标投影点和准星的差，换成视角的正切再换成度
    float sx, sy;
    if (!WorldToScreen(p, 1.0f, 1.0f, sx, sy)) {
        if (right)
            *right = 0;
        if (up)
            *up = 0;
        return 180.0f;
    }
    const float tanHalfV = cam_.tanHalfH / cam_.aspect;
    const float tx = (sx - cam_.retX) * 2.0f * cam_.tanHalfH;  // 向右为正
    const float ty = (cam_.retY - sy) * 2.0f * tanHalfV;       // 向上为正
    const float k = 180.0f / 3.14159265f;
    if (right)
        *right = std::atan(tx) * k;
    if (up)
        *up = std::atan(ty) * k;
    return std::atan(std::sqrt(tx * tx + ty * ty)) * k;
}

// 把游戏自己的「看不看得见」记录对到每个角色上
void World::ReadVisibility()
{
    if (npcs_.empty() || !SaneAddr(targeting_))
        return;
    const int32_t count = proc_.Read<int32_t>(targeting_ + kTrackCount);
    if (count > 0 && count <= kTrackMaxEntries) {
        elems_.resize(static_cast<size_t>(count) * kTrackEntrySize);
        if (proc_.ReadRaw(targeting_, elems_.data(), elems_.size())) {
            for (int i = 0; i < count; ++i) {
                const uint8_t* e = elems_.data() + static_cast<size_t>(i) * kTrackEntrySize;
                const uint8_t flags = e[0x94];
                if (!(flags & 2))
                    continue;
                const uintptr_t node = At<uintptr_t>(e, 0x18);
                const uint32_t id = At<uint32_t>(e, 0x20);
                for (Npc& n : npcs_) {
                    if (n.id == id && n.handleNode == node) {
                        n.vis = flags & 1 ? Vis::Visible : Vis::Occluded;
                        n.visFlags = flags;
                        break;
                    }
                }
            }
        }
    }
    for (const Npc& n : npcs_) {
        if (n.rel != Relation::Enemy || n.dead)
            continue;
        // 只统计画面里的：这个标志对画面外的目标没有意义
        float sx, sy;
        if (!WorldToScreen(n.head, 1.0f, 1.0f, sx, sy) || sx < 0 || sx > 1 || sy < 0 || sy > 1) {
            ++stats_.offscreen;
            continue;
        }
        if (n.vis == Vis::Visible)
            ++stats_.visible;
        else if (n.vis == Vis::Occluded)
            ++stats_.occluded;
        else
            ++stats_.untracked;
    }
}

// 零扩散的两处代码补丁。原字节对不上（版本不对、或者别的工具改过）就不动
void World::ApplyCodePatches(bool want)
{
    int state = 0;
    for (CodePatch& cp : spreadPatches_) {
        const uintptr_t addr = proc_.Base() + cp.rva;
        uint8_t cur[8]{};
        if (!proc_.ReadRaw(addr, cur, cp.len))
            continue;
        const bool isOrig = std::memcmp(cur, cp.orig, cp.len) == 0;
        const bool isPatch = std::memcmp(cur, cp.patch, cp.len) == 0;
        if (want) {
            if (isPatch) {
                cp.applied = true;
            } else if (isOrig && proc_.EnableWrite() && proc_.PatchCode(addr, cp.patch, cp.len)) {
                cp.applied = true;
            } else if (!isOrig) {
                state = -1;
                continue;
            }
            if (cp.applied && state == 0)
                state = 1;
        } else if (isPatch) {
            // 还原：只在现在确实是我们的补丁时才写回原字节
            if (proc_.EnableWrite() && proc_.PatchCode(addr, cp.orig, cp.len))
                cp.applied = false;
        } else {
            cp.applied = false;
        }
    }
    spreadState_ = state;
}

bool World::WorldToScreen(const Vec3& p, float w, float h, float& sx, float& sy, float* depth) const
{
    const float* m = cam_.vp;
    const float cx = p.x * m[0] + p.y * m[4] + p.z * m[8] + m[12];
    const float cy = p.x * m[1] + p.y * m[5] + p.z * m[9] + m[13];
    const float cw = p.x * m[3] + p.y * m[7] + p.z * m[11] + m[15]; // = 沿视线方向的距离
    if (cw < 0.05f)
        return false;
    sx = (cx / cw * 0.5f + 0.5f) * w;
    if (cam_.mirrored)
        sx = w - sx; // 画面被左右翻转了（赴死之旅的镜像修改项）
    sy = (0.5f - cy / cw * 0.5f) * h;
    if (depth)
        *depth = cw;
    return true;
}

} // namespace game
