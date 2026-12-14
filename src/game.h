#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "hook_link.h"
#include "process.h"

// The Last of Us Part II Remastered 外部只读数据层。
// 每个偏移的来历和核实过程见 docs/findings.md；换游戏版本要先跑 tools/resolve.py 重新定位。
namespace game {

// ---- v1.6.10721.0105（PE 时间戳对不上就整体停用，不拿错的偏移去读）----
constexpr uint32_t kBuildTimestamp = 0x687DF976;
constexpr uintptr_t kPlayerHandleRva = 0x41227B0;  // 句柄节点指针；Process* = [节点+8]
constexpr uintptr_t kPlayerIdRva = 0x41227B8;      // 要等于 Process+0x94
constexpr uintptr_t kComponentsRva = 0x4250BB0;    // EngineComponents 表
// 赴死之旅的「镜像」修改项：整个画面左右翻转。脚本函数 is-mirror-enabled?（0xC93AF0）读的是 [组件 0] + 0x3FEF 这个 byte
constexpr uintptr_t kMirrorFlagOff = 0x3FEF;
constexpr int kNpcManagerIndex = 16;
constexpr uintptr_t kRenderCameraRva = 0x834F2C0;  // 渲染相机数组，0 号 = 主视角
constexpr uintptr_t kFactionMgrRva = 0x93A08F0;    // +0 阵营数(byte)，+8 敌对位图*，+0x10 友好位图*
constexpr uintptr_t kRogueModeRva = 0x4169F98;     // byte：在赴死之旅里
constexpr uintptr_t kRogueDailySeedRva = 0x4162D64; // 每日挑战种子，普通一局 = 0
constexpr uintptr_t kRogueMenuTypeRva = 0x4144614; // 菜单里选的类型，2 = 每日挑战

// 瞄准相机（CameraControlZoom）每帧读的「瞄准请求」，脚本函数 player-aim-at-attach-point 写的就是它。
// 举枪时引擎自己取目标挂点的位置、按转速把相机转过去并锁住；没举枪时这个请求不起作用。
//   +0x00 byte  启用          +0x08 目标句柄 {节点指针, 进程 id}      +0x18 挂点名哈希（0 时引擎默认 targHead）
//   +0x20 byte  句柄失效时改用坐标         +0x30 BoundFrame（0x50，世界坐标在 +0x60）
//   +0x80 float 弹簧强度（负数 = 不用弹簧、直接对准；0 = 完全不拉，别用）
//   +0x84 float 转速（每秒转几个 90 度）   +0x88 byte 缓动曲线（0 = 线性）
constexpr uintptr_t kAimReqRva = 0x4104670;
constexpr size_t kAimReqSize = 0x90;

// 游戏自带的开发调试开关（开发菜单里的勾选项绑的全局 byte，零售版的武器代码照样在读）
constexpr uintptr_t kDbgInfiniteAmmoRva = 0x4103B4D;   // 「Infinite Ammo」
constexpr uintptr_t kDbgNoReloadRva = 0x4103B51;       // 「No Reload」
constexpr uintptr_t kDbgKickbackRva = 0x4104A3F;       // 「Enable Firearm Kickback」，默认 1
constexpr uintptr_t kDbgNoCameraSwayRva = 0x4104A45;   // 「Disable Camera Sway」
constexpr uintptr_t kDbgNoReticleSwayRva = 0x4104A46;  // 「Disable Reticle Sway」
constexpr uintptr_t kDbgNoWeaponSwayRva = 0x4104A47;   // 「Disable Weapon Sway」
constexpr uintptr_t kDbgBestAccuracyRva = 0x41049AC;   // 脚本函数 player-force-best-accuracy 置的那个

// 引擎的设置系统（SettingsControl）。登记过默认值的变量归它管：直接改变量会被它按默认值改回去，
// 要连它池子里那条「默认值记录」的数据一起改。实测 Infinite Ammo 和 No Reload 两个归它管
constexpr uintptr_t kSettingsControlRva = 0x8D60110;
constexpr uintptr_t kSettingsPoolBase = 0x9600;   // 记录池基址
constexpr uintptr_t kSettingsMaxCount = 0x9990;   // 池里最多几条（u32）
constexpr size_t kSettingSize = 0xA0;
constexpr uintptr_t kSettingValuePtr = 0x28;      // 这条记录管的变量
constexpr uintptr_t kSettingData = 0x40;          // 记录自带的数据（默认值就存这）
constexpr uintptr_t kSettingFlags = 0x91;         // 第 3 位 = 带数据
constexpr uintptr_t kSettingKey = 0x98;
constexpr uint64_t kSettingDefaultKey = 0x6FDA49EC83887CAFull; // 默认值记录都用这个键

// 渲染相机
constexpr uintptr_t kCamFov = 0x00;       // 水平 FOV（度）
constexpr uintptr_t kCamWorld = 0x10;     // 4x4：行 0/1/2 = 右 / 上 / 前，行 3 = 位置
constexpr uintptr_t kCamView = 0x50;      // 视图矩阵，行向量约定：clip = [x y z 1] * 视图 * 投影
constexpr uintptr_t kCamProj = 0x90;      // 投影矩阵。第 3 行前两项是抗锯齿的亚像素抖动，每帧都变
// +0xD0 有游戏算好的视图投影，但带着上面那个抖动（实测暂停时标记会晃 ±1.5 像素），所以不用它，自己乘
constexpr size_t kCamReadSize = 0xD0;

// Process / Character
constexpr uintptr_t kProcTypeId = 0x48;        // 类名的 FNV-1a 64
constexpr uintptr_t kProcId = 0x94;
constexpr uintptr_t kProcPos = 0x130;          // 脚底
constexpr uintptr_t kProcAnimData = 0x1C0;     // FgAnimData*
constexpr uintptr_t kProcFaction = 0x200;      // byte
constexpr uintptr_t kProcHealthSystem = 0x610;
constexpr size_t kProcReadSize = 0x618;
// 玩家的瞄准组件 = [Player+0x3278]。准星不在屏幕正中心：按 1920x1080 算，位置 = (960, 540) + 下面几组偏移之和
//   +0x08/+0x0C 基础偏移（实测 0, -45：准星比屏幕中心高 45 像素）  +0x10/+0x14 后座  +0x18/+0x1C 晃动  +0x20.. 其他
constexpr uintptr_t kPlayerAimComp = 0x3278;
// 玩家的目标跟踪器 = [Player+0x3270]：游戏为瞄准辅助给附近每个可瞄目标记的一条记录，里面有「从玩家这边看不看得见」。
// 脚本函数 player-target-is-visible（0xCA8C80）和 object-on-screen-and-visible?（0x41BAD0）读的就是它。
//   +0x5200 条数（int）；每条 0xA0：+0x18 目标句柄 {节点, id}，+0x28 类型（1 = 角色），
//   +0x30 起各部位的编号，+0x3F 起各部位看不看得见，+0x90 部位数，+0x94 标志：第 1 位 = 记录有效，第 0 位 = 看得见
constexpr uintptr_t kPlayerTargeting = 0x3270;
constexpr uintptr_t kTrackCount = 0x5200;
constexpr size_t kTrackEntrySize = 0xA0;
constexpr int kTrackMaxEntries = 131;

// 零扩散：开火函数 PlayerFire::UpdateFireQueue（0xB9AEE0）往子弹参数里填 4 个散布值的地方，改成填 0
constexpr uintptr_t kPatchSpreadA = 0xB9B026;   // vmovups xmm7,[rax]        → vxorps xmm7,xmm7,xmm7
constexpr uintptr_t kPatchSpreadB = 0xB9B07E;   // vmovss xmm0,[rax+0xE8]    → vxorps xmm0,xmm0,xmm0 + nop（散布下限）

// ---- 魔法子弹 ----
// 武器对象上有个一次性的「下一发的初速度」：开火函数（0x118CEF0）每发读一次，有就用它当方向（长度当弹速），读完清零。
// 引擎自己也这么用（0xBB554D、0xA8CA0F：先写这个再调开火）。我们锁着目标时每帧把它写成「朝目标、原弹速」。
constexpr uintptr_t kPlayerFireCtrl = 0x2F70;      // 玩家的开火控制器
constexpr uintptr_t kFireCtrlWeapon = 0xC0;        // 当前武器的句柄 {节点, +8 id}
constexpr uintptr_t kWeaponName = 0x840;           // 武器名 sid（pistol-beretta 这种）
constexpr uintptr_t kWeaponCurAmmo = 0xB28;        // 当前弹种 sid，0 = 用默认的
constexpr uintptr_t kWeaponShotVelHas = 0xF30;     // byte
constexpr uintptr_t kWeaponShotVel = 0xF40;        // 4 个 float
// 弹速从游戏的静态数据里查：武器名 → 武器表 → 弹种名 → 脚本符号表 → 弹种定义
constexpr uintptr_t kWeaponTableRva = 0x4194D98;   // → 表 {int 个数, +8 排好序的武器名 sid, +0x10 条目指针}；条目 +0x10 = 武器定义，+0x28 = 直接指定的弹种
constexpr uintptr_t kScriptSortedRva = 0x82478F8;  // ScriptManager::Lookup 先查的排序表 → {条目（16 字节 {sid, 值}）, +8 个数}
constexpr uintptr_t kScriptBucketsRva = 0x82476D8; // 再查的哈希表：桶 [sid 低 32 位 % 桶数]，节点 +0 下一个 / +0x10 sid / +0x18 值
constexpr uintptr_t kScriptBucketCountRva = 0x8247768;
constexpr uintptr_t kAmmoProjType = 0x00;          // sid：0 = 开火当帧直接结算；ProjectileBullet = 有飞行时间；ProjectileArrow = 箭
constexpr uintptr_t kAmmoSpeed = 0x94;             // 弹速（米/秒）

// 血量系统：+0x40 当前（int），上限 = +0x4C + +0x50 + +0x54。游戏自己的死亡判定就是 当前 <= 0
constexpr uintptr_t kHealthCur = 0x40;
constexpr uintptr_t kHealthMaxParts = 0x4C;

// FgAnimData：+0x28 骨架，+0x40 关节缓存（其中 +0x60 世界坐标有效位图，+0xA8 世界定位数组）
constexpr uintptr_t kAnimSkeleton = 0x28;
constexpr uintptr_t kAnimValidBits = 0x40 + 0x60;
constexpr uintptr_t kAnimWorldLocs = 0x40 + 0xA8;
constexpr size_t kAnimReadSize = 0xF0;
constexpr uintptr_t kSkelJointCount = 0x48;
constexpr uintptr_t kSkelJointNames = 0x68;   // 每项 16 字节 {名字哈希, const char*}
constexpr size_t kJointLocSize = 0x20;        // 位置 xyzw + 四元数

// 引擎的 StringId64
constexpr uint64_t Sid(const char* s)
{
    uint64_t h = 0xCBF29CE484222325ull;
    while (*s) {
        h ^= static_cast<uint8_t>(*s++);
        h *= 0x100000001B3ull;
    }
    return h;
}

struct Vec3 {
    float x, y, z;
};

enum Bone : int {
    kHead, kNeck, kChest, kPelvis,
    kLShoulder, kLElbow, kLWrist, kRShoulder, kRElbow, kRWrist,
    kLHip, kLKnee, kLAnkle, kRHip, kRKnee, kRAnkle,
    kLEye, kREye,
    kBoneCount
};

// 阵营关系读游戏自己的矩阵（剧情里会改，比如换主角以后），不写死
enum class Relation : uint8_t { Neutral, Friend, Enemy };

// 从玩家这边看不看得见（游戏自己的记录）。Unknown = 游戏没在跟踪它（太远、不在视野附近）
enum class Vis : uint8_t { Unknown, Visible, Occluded };

struct Npc {
    uintptr_t addr;       // 这一帧的 Process*（对象会搬家，别跨帧存）
    uintptr_t handleNode; // 句柄节点（不搬家），和 id 一起就是引擎的对象句柄
    uint32_t id;
    uint64_t typeId;
    uint8_t faction;
    Relation rel;
    Vec3 pos;             // 脚底
    Vec3 head;            // 头的中心：双眼中点和 headb 的中间；没有眼睛就 headb；都没有就按脚底估
    bool hasHead;         // head 来自真实关节
    Vec3 bones[kBoneCount];
    uint32_t boneMask;    // 第 i 位 = bones[i] 这一帧有效
    int health, maxHealth;
    bool hasHealth;
    bool dead;
    Vis vis;
    uint8_t visFlags;     // 跟踪记录的原始标志（记数据用）
    float dist;           // 相机到头
    bool trap = false;    // 绊线雷（自瞄当普通敌人处理；head = 炸药罐，取游戏瞄准跟踪器给的点）
};

struct Camera {
    float vp[16]{};       // 视图 x 去掉抖动的投影
    Vec3 pos{};
    Vec3 fwd{};           // 相机朝向（单位向量）
    Vec3 right{}, up{};
    float aspect = 16.0f / 9.0f;   // 宽 / 高，从投影矩阵里取
    float retX = 0.5f, retY = 0.4583f; // 准星在屏幕上的位置（0~1，左上角为原点）
    float fovDeg = 0;     // 水平 FOV；举枪时会变小
    float tanHalfH = 1.0f;
    bool valid = false;
    bool mirrored = false; // 镜像模式：游戏把画面左右翻转了，屏幕 x 要跟着翻
};

struct AimParams {
    bool enabled = false;
    float fovDeg = 12.0f;   // 只锁准星这个角度以内的敌人
    float speed = 8.0f;     // 转速：每秒转几个 90 度。越小越柔
    float maxDist = 80.0f;
    bool chest = false;     // 瞄胸口而不是头
    bool visibleOnly = true; // 不锁游戏判定为「被挡住」的
    bool magicBullet = true; // 锁着目标时每一发直接朝目标飞
    // false = 瞄准键刚松开的那一小段：不再拉镜头、不换目标，只让魔法子弹继续盯着原来的目标。
    // 扣扳机到子弹真正打出去之间隔着几帧，松键的瞬间那一发往往还没出膛
    bool camera = true;
    // 静默瞄准：不管拉不拉镜头，子弹都直接打向锁定的目标（和魔法子弹一样，但不依赖自瞄开关）
    bool silent = false;
    // 选目标：true = 锁定范围内离人物最近的（默认，用户定的），false = 离准星最近的
    bool nearestToPlayer = true;
    // 绊线雷也当目标：自瞄、魔法子弹、障碍判断都和敌人一样（用户 2026-12-10）
    bool traps = true;
};

struct WeaponMods {
    bool infiniteAmmo = false;
    bool noReload = false;
    bool noRecoil = false;
    bool bestAccuracy = false;
    bool zeroSpread = false;   // 这一项是改代码（两处、共 12 字节），其余是改数据
};

struct AimInfo {
    bool locked = false;    // 请求已经交给引擎
    uint32_t targetId = 0;
    float errDeg = 0;       // 相机朝向和目标的夹角
    bool aiming = false;    // 玩家举着枪（FOV 变小了）
};

// ---- 拾取物 ----
// 进程记录表：每条 0x60，+0x00 / +0x08 = Process*，Process+0x80 指回这条；玩家句柄节点就在表里（findings 第 12 节）。
// 拾取物都从 ProcessPickup 派生：ItemPickup = 物资，HiddenTreasure = 收藏品；另有 JournalTreasure = 日记条目、UpgradeManualPickup = 训练手册
constexpr size_t kProcRecordSize = 0x60;
constexpr uintptr_t kProcRecordBack = 0x80;
constexpr uintptr_t kPickupItemId = 0x640;   // ItemPickup：物品 sid；紧跟着 +8 是数量（int）

// 可开的容器（抽屉、柜子）= OpenableObject：+0x620 里面要生成的东西的名字（sid，*none* = 空的），+0x6E0 状态（0 = 没开过，实测开过的是 2），
// +0x6E8 已生成的拾取物句柄，+0x720 物品 sid（见过 parts，不是每个都有）。有些容器里的东西要等打开才生成，之前场景里没有那个拾取物对象。
enum class PickupKind : uint8_t { Supply, Ammo, Collectible, Journal, Manual, Container, Trap, Interact, Safe };

// 保险柜（脚本 ss-tumbler-safe，2026-12-11 实读 res-infected-streets-safe-01）：多数是 ConversationPiece。
// 对象 +0x150 = 刷出点；刷出点 +0xB8 = 标签表指针（指向刷出点 +0xC8），+0xC0 = 条数，每条 {u64 键 sid, 值指针}；
// 值 = {u16 类型（1 = int32）, …, +8 数据指针}。密码是键 0x110CB509046DEE0C（名字没反查出来）的整数，308265 = 30-82-65。
// 对象里有指针指向脚本实例：实例 +0x18 = 脚本名，+0x50 = 当前状态（转密码盘时是 input-number）
constexpr uintptr_t kProcSpawner = 0x150;
constexpr uint64_t kSafeCodeTag = 0x110CB509046DEE0Cull;
constexpr uintptr_t kScriptName = 0x18;
constexpr uintptr_t kScriptState = 0x50;
// 6 位以内按两位一组写成 30-82-65，更长的原样写
void FormatSafeCode(int code, char* out, size_t n);

// 绊线雷 = ProcessTripWire：+0x130 = root 关节（炸药罐在它上方 0.25 米），+0x61A 已经炸过（脚本函数 has-trip-wire-been-detonated?）。
// 绊线的形状按骨架画：14 个关节 root / stake / tripWire_a..i / stake_block / destr / stake1，
// 线 = stake → tripWire_a..i → stake1（2026-12-10 实读）。+0x2A0 只是物体朝前 1 米的点，不是线
constexpr uintptr_t kTripWireDetonated = 0x61A;

// 收藏品定义表 [[exe+0x3D72C18]+0x1178] → {int 个数（273）, +8 条目}，每条 0xE8，+0x30 = 代号字符串。
// 场景里的收藏品（交易卡、硬币、笔记等，多数是 ConversationPiece）的模型名（+0x180）就是这个代号（2026-12-10 实读）
constexpr uintptr_t kTreasureRootRva = 0x3D72C18;
constexpr uintptr_t kTreasureTableOff = 0x1178;
constexpr size_t kTreasureEntrySize = 0xE8;
constexpr uintptr_t kProcArt = 0x180;
constexpr int kTrapWirePts = 11;

struct Pickup {
    uintptr_t record;
    uint32_t id;
    PickupKind kind;
    std::string name;        // 收藏品：定义表里的代号（如 card-bk、coin-ohio、wat-…-note）
    Vec3 wire[kTrapWirePts]; // 陷阱：绊线的折线（stake → tripWire_a..i → stake1）
    int wireCount = 0;
    Vis vis = Vis::Unknown;  // 陷阱：游戏瞄准跟踪器给的看得见 / 被挡
    Vec3 aim;                // 陷阱：跟踪器给的瞄准点（炸药罐）
    uint64_t item;
    int amount;
    Vec3 pos;
    float dist;          // 到相机
    const char* label;
    bool known;          // label 是认出来的物品名（不是「物资」「未开的容器」这种统称）
    int code = -1;       // 保险柜：密码（整数，308265 = 30-82-65）
    uintptr_t script = 0; // 保险柜：脚本实例
    bool active = false;  // 保险柜：正在转密码盘（脚本状态 input-number）
};

struct Stats {
    int npcs = 0;          // NpcManager 里有效的
    int enemiesAlive = 0;
    int visible = 0, occluded = 0, untracked = 0;   // 屏幕内活着的敌人里，游戏判定看得见 / 被挡 / 没在跟踪
    int offscreen = 0;                              // 活着但不在画面里的敌人
    int noHead = 0;        // 头部关节读不到 / 有效位没亮（靠估算）的个数
    int readFails = 0;     // 这一帧读内存失败的对象数
    double updateUs = 0;
};

class World {
public:
    // 每帧调用：没连上就每秒试一次连接；连上了读相机、玩家、阵营、NPC
    void Update();

    bool Attached() const { return attached_; }
    bool VersionOk() const { return versionOk_; }
    uint32_t SeenTimestamp() const { return seenTimestamp_; }
    DWORD Pid() const { return proc_.Pid(); }
    HWND GameWindow() const { return proc_.Window(); }

    const Camera& Cam() const { return cam_; }
    bool PlayerValid() const { return playerValid_; }
    const Vec3& PlayerPos() const { return playerPos_; }
    const std::vector<Npc>& Npcs() const { return npcs_; }
    // 每帧调：每 0.5 秒扫一遍进程记录表找拾取物，其余时间只更新距离
    void UpdatePickups(bool collectibles, bool supplies, bool traps, bool interacts = false, bool safes = false);
    const std::vector<Pickup>& Pickups() const { return pickups_; }
    int CollectibleCount() const { return collectibleCount_; }
    double PickupScanMs() const { return pickupScanMs_; }
    const Stats& GetStats() const { return stats_; }

    // 赴死之旅的每日挑战（有全球排行榜）：辅助在里面整体停用
    bool DailyRun() const { return dailyRun_; }
    // 设置里打开了「每日挑战里也启用」：不再按每日挑战停用
    void SetAllowDaily(bool v) { allowDaily_ = v; }

    // 武器类开关：每帧调用（内部每 100 毫秒核对一次）。开 = 把游戏自己的调试开关写成对应值，关 = 写回原值
    void UpdateWeaponMods(const WeaponMods& m);
    void ReleaseWeaponMods() { UpdateWeaponMods(WeaponMods{}); }
    // 现在游戏里这几个开关实际是不是我们要的值（给菜单显示用）
    int WeaponModsApplied() const { return modsApplied_; }
    // 零扩散的代码补丁现在的状态：0 没打，1 打上了，-1 原字节对不上所以没敢打
    int SpreadPatchState() const { return spreadState_; }

    // 自瞄：每帧调用。选准星附近的敌人，把「瞄准请求」指过去；转相机的事由引擎做
    void UpdateAim(const AimParams& p);
    // 撤掉请求并恢复原值（关功能、退出时调）
    void ReleaseAim();
    // 退出时：让注入的 DLL 摘钩子、自己卸掉
    void ReleaseHook() { hook_.Unload(); }
    const AimInfo& Aim() const { return aimInfo_; }
    // 逐帧记录每次锁定（相机朝向、目标、偏差），写到这个 CSV；空 = 不记
    void SetAimTracePath(std::wstring path) { aimTracePath_ = std::move(path); }
    // 取走这一帧攒下的事件说明（写运行记录用）
    std::vector<std::string> TakeEvents() { return std::move(events_); }

    // 某个世界点偏离准星多少度（不是偏离屏幕中心）。right / up 给出带符号的分量：正 = 目标在准星右边 / 上面
    float AngleFromReticle(const Vec3& p, float* right = nullptr, float* up = nullptr) const;

    // 世界坐标 → 屏幕像素；depth = 沿视线方向的距离（米）。在相机后面返回 false
    bool WorldToScreen(const Vec3& p, float w, float h, float& sx, float& sy, float* depth = nullptr) const;

private:
    struct SkelInfo {
        uint32_t count = 0;
        int16_t idx[kBoneCount];
        int maxIdx = -1;
        ULONGLONG resolvedAt = 0;
    };

    void TryAttach();
    void ReadCamera();
    void ReadPlayer();
    void ReadFactions();
    void ReadModeFlags();
    void ReadNpcs();
    bool ReadNpc(uintptr_t proc, uint32_t id, Npc& out);
    void EndLock(const char* why);
    const SkelInfo* Skeleton(uintptr_t skel);
    Relation RelationTo(uint8_t faction) const;

    GameProcess proc_;
    bool attached_ = false;
    bool versionOk_ = false;
    uint32_t seenTimestamp_ = 0;
    ULONGLONG lastAttachTry_ = 0;
    ULONGLONG lastSlowRead_ = 0;

    Camera cam_;
    bool playerValid_ = false;
    uintptr_t playerAddr_ = 0;
    Vec3 playerPos_{};
    uint8_t playerFaction_ = 2;
    bool dailyRun_ = false;
    bool allowDaily_ = false;

    uint8_t factionCount_ = 0;
    std::vector<uint64_t> enemyBits_, friendBits_;

    std::vector<Npc> npcs_;

    struct RecInfo {
        uintptr_t ptr = 0;
        uint64_t type = 0;
        uint32_t id = 0;
        uint64_t art = 0;   // +0x180 模型名
        int32_t safeCode = -1;   // 保险柜密码（不是保险柜 = -1）
        uintptr_t script = 0;    // 保险柜的脚本实例
    };
    int ReadSafeCode(uintptr_t obj);
    void UpdateSafes();
    uintptr_t FindScript(uintptr_t obj, uint64_t name);
    uint32_t safeShown_ = 0;     // 上次记日志的保险柜（对象 id），免得刷屏
    uint64_t safeState_ = 0;
    void BuildTreasureSet();
    struct TreasureInfo {
        std::string code;   // 定义表里的代号，如 card-bk
        uint64_t textKey;   // 条目 +0x08：名字的文字键
    };
    std::unordered_map<uint64_t, TreasureInfo> treasureCodes_; // 按代号的哈希（= 场景里对象 +0x180 的模型名）
    // 游戏的本地化文字（从安装目录的 core.psarc 读，见 textdb.h），每个游戏进程读一次
    std::unordered_map<uint64_t, std::string> text_;
    DWORD textPid_ = 0;
    void LoadText();
    uintptr_t treasureTable_ = 0;
    ULONGLONG treasureAt_ = 0;
    void ScanPickups(bool collectibles, bool supplies, bool traps, bool interacts, bool safes);
    void BuildAmmoSet();
    std::unordered_map<uintptr_t, RecInfo> recCache_;
    std::vector<Pickup> pickups_;
    std::vector<uint64_t> ammoSids_;   // 武器表里出现过的所有弹种（排好序）
    uintptr_t ammoTable_ = 0;
    std::vector<uint8_t> recBuf_;
    ULONGLONG lastPickupScan_ = 0;
    uint32_t pickupScanSeq_ = 0;
    int collectibleCount_ = 0;
    double pickupScanMs_ = 0;
    // 关节的「世界坐标有效位」在动画更新的间隙里会短暂全灭（实测每秒几次），那一帧沿用上次读到的
    struct BoneCache {
        Vec3 bones[kBoneCount]{};
        Vec3 posAt[kBoneCount]{};
        ULONGLONG at[kBoneCount]{};
    };
    std::unordered_map<uint32_t, BoneCache> boneCache_;
    bool reticleSwayOff_ = false;
    std::unordered_map<uintptr_t, SkelInfo> skeletons_;
    std::vector<uint8_t> elems_, joints_, names_; // 复用的读缓冲
    Stats stats_;

    // 自瞄状态
    struct AimState {
        uint32_t targetId = 0;
        bool active = false;        // 游戏里的启用位现在是我们写的 1
        ULONGLONG reenableAt = 0;   // 换目标要先撤掉请求隔几帧，引擎才会重新起一次平滑
        bool haveOrig = false;
        uint8_t orig[kAimReqSize]{};
        // 一次锁定的统计
        ULONGLONG lockStart = 0;
        uint64_t targetType = 0;
        float startErr = 0;
        double convergeMs = -1;
        int aimFrames = 0, afterFrames = 0, flagResets = 0;
        double afterSum = 0, afterMax = 0;
    } aim_;
    AimInfo aimInfo_;
    float baseFov_ = 0;

    // 武器类开关：每个调试 byte 记一下原值，关的时候写回去
    struct DbgFlag {
        uintptr_t rva;
        uint8_t onValue;
        bool have = false;
        uint8_t orig = 0;
        uintptr_t recData = 0;   // 设置系统里它的默认值记录的数据地址（0 = 没登记，不归设置系统管）
        bool haveRec = false;
        uint8_t origRec = 0;
    };
    void FindSettingRecords();
    void ReadVisibility();
    void ApplyCodePatches(bool want);
    void UpdateMagic(bool want, const Npc* target, const Vec3& pt);
    void DisarmMagic();
    void StartShotProbe(const magicipc::Shared* sh);
    void RefreshTrapTargets();
    void UpdateTrapVis();
    void ReadTrapWire(uintptr_t obj, Pickup& pk);
    void UpdateShotProbe();
    void FlushMagic();
    bool ResolveAmmo(uintptr_t weapon);
    uintptr_t ScriptLookup(uint64_t sid);
    // 位置只在游戏过了一帧时才变：用相邻两次变化估速度
    struct MotionTrack {
        Vec3 last{};
        double lastAt = 0;
        Vec3 vel{};
        double period = 0;     // 相邻两次变化的间隔 ≈ 游戏一帧
        bool have = false;
        void Feed(const Vec3& p, double now);
    };
    struct MagicState {
        uint32_t id = 0;       // 交给 DLL 的那把武器的 Process id
        bool armed = false;    // 正在让 DLL 改这把枪的方向
        long seenShots = 0;    // DLL 的累计发数，上次看到的值
        uint64_t weaponSid = 0, curAmmo = 0, projType = 0;
        float speed = 0;
        bool ammoOk = false;
        ULONGLONG ammoAt = 0;
        uint64_t loggedWeapon = 0, loggedAmmo = 0;
        int shots = 0, hits = 0;       // 这次锁定里：被游戏用掉的次数（= 发数）、打完目标掉血的次数
        bool pending = false;
        double pendingAt = 0;
        int pendingHealth = -1, lastHealth = -1;
        uint32_t pendingTarget = 0, trackId = 0;
        bool trackIsTrap = false;
        int lockVis[3]{}, hitVis[3]{};  // 核对障碍判断用：锁定期间 / 掉血那一刻，目标被标成 没跟踪 / 看得见 / 被挡 各多少次
        MotionTrack target;
        bool aimChest = false;  // 这次瞄的是胸口（不是头）
        LONG seenShotSeq = 0;
        // 弹道核对：最近一发改过方向的子弹，等它飞到目标那儿时看目标偏了多少
        struct Probe {
            bool active = false, arrived = false, dropped = false, chest = false;
            uint32_t target = 0;
            double shotAt = 0, arriveAt = 0;
            float start[3]{}, dir[3]{};
            float dist = 0, aimMiss = 0, headMiss = -1, moveFromStart = 0;
            int startHealth = -1;
            Vec3 prevH{}, startH{};
            double prevAt = 0;
            bool havePrev = false;
        } probe;
    } magic_;
    hooklink::Link hook_;
    struct CodePatch {
        uintptr_t rva;
        uint8_t len;
        uint8_t orig[8];
        uint8_t patch[8];
        bool applied = false;
    };
    CodePatch spreadPatches_[2] = {
        { kPatchSpreadA, 4, { 0xC5, 0xF8, 0x10, 0x38 }, { 0xC5, 0xC0, 0x57, 0xFF } },
        { kPatchSpreadB, 8, { 0xC5, 0xFA, 0x10, 0x80, 0xE8, 0x00, 0x00, 0x00 }, { 0xC5, 0xF8, 0x57, 0xC0, 0x0F, 0x1F, 0x40, 0x00 } },
    };
    uintptr_t targeting_ = 0;
    std::vector<uint8_t> trapTrack_;
    std::vector<Npc> trapTargets_; // 自瞄候选里的绊线雷，每帧从拾取物扫描结果 + 瞄准跟踪器重建
    ULONGLONG lastSettingsScan_ = 0;
    std::vector<uint8_t> settingsBuf_;
    DbgFlag dbgFlags_[7] = {
        { kDbgInfiniteAmmoRva, 1 }, { kDbgNoReloadRva, 1 }, { kDbgKickbackRva, 0 }, { kDbgNoCameraSwayRva, 1 },
        { kDbgBestAccuracyRva, 1 }, { kDbgNoReticleSwayRva, 1 }, { kDbgNoWeaponSwayRva, 1 },
    };
    ULONGLONG lastModsTick_ = 0;
    int modsApplied_ = 0;
    int spreadState_ = 0;
    struct AimSample {
        float ms, fov, err, errRight, errUp, dist;
        Vec3 camPos, camFwd, target, npcPos;
        uint8_t aiming, flag;
    };
    std::vector<AimSample> aimTrace_;
    std::wstring aimTracePath_;
    int aimLockSeq_ = 0;
    std::vector<std::string> events_;
};

} // namespace game