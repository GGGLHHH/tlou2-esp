# 逆向笔记（已核实的数据）

游戏：The Last of Us Part II Remastered，`tlou-ii.exe` v1.6.10721.0105，PE 时间戳 `0x687DF976`，
内部代号 t2r（PDB 路径 `t2r-pc-1.6.0\...\t2r-steam.pdb`）。可执行文件没加壳，带大量调试字符串和函数签名。
下文 RVA 都相对模块基址。**换版本后先跑 `tools/resolve.py` 和 `tools/natives.py` 重新定位，别直接用这里的数。**

核实方式：2026-12-08 对运行中的游戏只读内存（ReadProcessMemory），把结果画到 PrintWindow 截图上人眼核对，
见 `logs/verify_w2s.jpg`。当时场景：赴死之旅遭遇战，3 个感染者（1 个已死、1 个在墙后）。

## 1. 定位方法（换版本时照做）

| 东西 | 怎么找 |
|---|---|
| 脚本原生函数（5604 个，认出名字 5588 个） | 注册处 `lea rax,[obj]; mov r8,<FNV-1a64(名字)>`；obj 初始化处 `lea rdx,[func]; lea rcx,[obj]; jmp`。全表在 `docs/script-natives.txt`（`tools/natives.py` 生成） |
| 名字哈希 StringId64 | FNV-1a 64（偏移 `0xcbf29ce484222325`，质数 `0x100000001b3`） |
| 玩家句柄 | 特征码见 `tools/resolve.py`（GetPlayer 里的 `mov rcx,[PlayerHandle]`） |
| 其余全局变量 | 反汇编对应的原生函数（`tools/disasm.py <rva>`），它们就是一两行取值 |

## 2. 全局变量（v1.6）

| RVA | 内容 |
|---|---|
| `0x41227B0` | 玩家句柄节点指针；`Process* = [节点+8]`，有效条件 `[Process+0x94] == [0x41227B8]` |
| `0x4250BB0` | EngineComponents 表，`Get(i) = 表[i]`（函数 `0x1270A80`）。0 = 相机管理，6 = LevelMgr，16 = NpcManager |
| `0x834F2C0` | 渲染相机数组，每项 `0x420`，0 号 = 主视角 |
| `0x4169F98` | byte：是否在赴死之旅（`is-rogue-mode?`） |
| `0x4162D70` | int：赴死之旅总模式（`rogue-get-overall-mode`），普通一局实测 = 0 |
| `0x4162D64` | int：每日挑战种子（`rogue-get-daily-run-seed`），普通一局实测 = 0 |
| `0x4144614` | int：菜单里选的赴死之旅类型，`== 2` 是每日挑战（`is-rogue-menu-for-daily-run`） |

函数：GetPlayer `0xDABEA0`，Event::Send `0x15734D0`，NpcManager::FindNpcByUserId `0x4A8D90`，GetAnyBuddy `0x531CA0`。

## 3. 渲染相机（`exe+0x834F2C0`）

| 偏移 | 内容 |
|---|---|
| `+0x000` | 水平 FOV（度），实测 73.74 |
| `+0x010` | 相机世界矩阵 4x4，行 0/1/2 = 右 / 上 / 前，行 3 = 位置 |
| `+0x050` | 视图矩阵 |
| `+0x090` | 投影矩阵（`[0][0]` 是负的） |
| `+0x0D0` | 游戏算好的视图投影矩阵。**带抗锯齿抖动，不要直接用** |

约定是行向量：`clip = [x y z 1] * 视图 * 投影`。
**抗锯齿抖动**：投影矩阵第 3 行前两项（`+0xB0`、`+0xB4`）是每帧变的亚像素偏移，`+0xD0` 那份现成的也带着它。
直接用的话，暂停时标记也会晃 ±1.5 像素（2026-12-08 用户报的「有点晃动」就是它，`tools/live.py camjitter` 可复现）。
做法：把这两项清零，自己算 视图 x 投影。实测清零后同一个点 946 次采样晃动 0.000 像素。

屏幕坐标：`sx = (clip.x/clip.w*0.5+0.5)*W`，`sy = (0.5-clip.y/clip.w*0.5)*H`，`clip.w < 0.05` 算在身后。已对图核实。

## 4. 对象（Process / NdGameObject / Character）

| 偏移 | 内容 |
|---|---|
| `+0x00` | 虚表。Player `exe+0x2CFC988`，Infected `exe+0x2B9E658` |
| `+0x40` | 类型记录指针（`+0x28` 起是祖先类型位图） |
| `+0x48` | 类型名哈希。实测见过：`Player`、`Infected`（感染者）、`Pirate`（人类敌人，实测阵营 3 = Militia）、`0xF46F927358AB6273`（同伴，阵营 7 = Buddy，判成友好） |
| `+0x94` | 进程 id（u32），用来验句柄 |
| `+0xB0` | 用户 id（名字哈希，NPC = 刷怪点名字） |
| `+0x130` | 位置 vec4（脚底） |
| `+0x140` | 朝向四元数 xyzw |
| `+0x1C0` | FgAnimData*（关节，见第 6 节） |
| `+0x200` | 阵营 id（byte）。实测玩家 = 2，感染者 = 6 |
| `+0x610` | 血量系统*（Character 才有） |

**对象会在内存里搬家**（引擎会整理进程堆）。每帧都要从句柄重新取指针，别缓存 `Process*`。

| `+0x80` | 自己的句柄节点指针（不搬家）；`{节点, +0x94 的 id}` 就是引擎的对象句柄 |
| `+0x1F0` | 挂点系统*：`+0x04` 个数，`+0x08` 数组（每项 0x40，名字哈希在 `+0x20`） |

### 阵营

id 按 InitFactionMgr 里的顺序：0 Object、1 Threat、2 Player、3 Militia（WLF）、4 Scar（塞拉菲特）、5 Slaver（响尾蛇）、
6 Infected、7 Buddy、8 Ally、9 Civilian、10 NetFfa、11～14 NetTeam0～3。

阵营管理器 `exe+0x93A08F0`：`+0x00` 阵营数（byte，= 15），`+0x08` 敌对位图*，`+0x10` 友好位图*，下标 = `a * 阵营数 + b`。
两个位都没有 = 中立。默认表在 `exe+0x35506A0`（15 行 x 31 字符，`+` 友好 `-` 敌对 `.` 中立）：
玩家对 Threat / Militia / Scar / Slaver / Infected 敌对，对 Buddy / Ally 友好，对 Civilian 中立。
剧情会改这张表，所以程序每秒读一次运行时的位图，不写死。实测运行时玩家那一行和默认表一致。

### 挂点（实测感染者 52 个、玩家 78 个）

`targHead`、`targHeadB`、`targJaw`、`targMouth`、`targNeck`、`targChest`、`targMidChest`、`targPelvis`、
`targL/RShoulder`、`targL/RElbow`、`targL/RWrist`、`targL/RUpperLeg`、`targL/RKnee`、`targL/RAnkle`、`root`、`leftHand`、`rightHand`…
列表工具：`tools/live.py attach`。

## 5. NPC 列表（NpcManager = 组件 16）

| 偏移 | 内容 |
|---|---|
| `+0x08` | 元素基址 |
| `+0x18` | 占用位图 |
| `+0x20` | 位数（实测 128） |
| `+0x40` | 元素步长（实测 0x30） |

元素：`+0x08` 句柄节点，`+0x10` 进程 id。`Process* = [节点+8]`，要求 `[Process+0x94] == id`。

## 6. 关节

`A = [obj+0x1C0]`（FgAnimData）：

- `[A+0x28]` = 骨架：`+0x48` 关节数；`+0x68` 名字表，每项 16 字节 `{名字哈希, const char* 明文}`。
- `A+0x40` = 关节缓存：`+0x60` 世界坐标有效位图；`+0xA8` 世界定位数组，每个 `0x20` = 位置 xyzw + 四元数。
- 按名字找序号 = 在名字表里找哈希（引擎函数 `0x1573820`）。

实测：玩家 322 个关节，感染者 179～181 个，暂停时有效位全亮。
**游戏运动时有效位会短暂全灭**（动画更新先清再算，外部异步读会撞上这个间隙，实测一个角色每 5 秒 30～40 帧）。那一帧要沿用上次读到的，不能当成「没有头」。
常用：`headb`（头，#7）、`l_eyeball` / `r_eyeball`、`neck`、`spined`（胸）、`pelvis`。序号随骨架变，要按名字查。

备用（没核实）：参考实现说蒙皮矩阵在 `AnimExecutionContext+112`（3x4，物体空间），世界定位读不到时用它。

## 7. 血量 / 死亡

血量系统（虚表 `exe+0x2FC1050`）：`+0x40` 当前血量（int），上限 = `+0x4C + +0x50 + +0x54`。
游戏自己的死亡判定（Character 虚函数 `+0xCE0` → 血量系统虚函数 `+0x28`）就是 `当前血量 <= 0`。
实测：玩家 60/100，站着的感染者 66/100，地上的尸体 0/70。

## 8. 自瞄：瞄准相机的「瞄准请求」

瞄准相机是 `CameraControlZoom`（camera-zoom.cpp）：`CameraStart` = `0x839420`，每帧的 `Prepare` = `0x83FAE0`。
只有举枪时这个相机才存在，所以下面的东西只在举枪时起作用。

**用的通路：`player-aim-at-attach-point`（`0xC961C0`）写的全局请求，`exe+0x4104670`，0x90 字节：**

| 偏移 | 内容 |
|---|---|
| `+0x00` | byte 启用（引擎的设置系统管着，脚本每调一次续 30 毫秒） |
| `+0x08` | 目标句柄 `{节点指针, 进程 id}` |
| `+0x18` | 挂点名哈希；脚本传 0 时引擎默认用 `targHead` |
| `+0x20` | byte：句柄失效时改用下面的坐标 |
| `+0x30` | BoundFrame（0x50）：`+0x00`/`+0x04` = `0x7FCCCCCC`（没绑刚体），`+0x20` 单位四元数，`+0x30` 本地坐标（= 全局 `+0x60`），`+0x40` 单位四元数 |
| `+0x80` | float 弹簧强度。**负数** = 不走弹簧，方向直接等于插值结果；`>= 0` 走临界阻尼弹簧，角频率 = 这个数 x 60。**0 = 弹簧完全不拉，相机不会动** |
| `+0x84` | float 转速：每秒混合量 = 这个数 ÷（夹角 ÷ 90°），也就是「每秒转几个 90°」 |
| `+0x88` | byte 缓动曲线（0 = 线性，1～27 见 `0x160DAE0`） |

引擎怎么用（`Prepare` 开头 + `0x842AB0`）：
1. 全局启用位从 0 变 1 时，把请求整个拷进相机对象（`+0x9F0` 起），混合进度 `+0x9E0` 置 -1。
2. 之后每帧：目标位置 = 句柄有效就取那个对象的挂点（`0xC46F10` → `0x11C4080`），否则取坐标。
3. 新方向 = 从「请求开始时的方向」到「指向目标的方向」做球面插值，进度按转速推进，到 1 以后每帧都正对目标。
4. **句柄 / 挂点 / 用坐标 这三项一变，引擎就不再更新**，所以换目标要先把启用位清掉隔几帧再写新的（程序里隔 60 毫秒）。

实机结果（2026-12-08，用户正常玩了约 2 分钟，40 多次锁定）：
- 启用位从外部写成 1 以后**没有被游戏改回过**（每次锁定都记了「改回 0 次」），所以外部写这条路成立。
- 第一版弹簧强度写的 0，结果没有一次收敛：`0x842AB0` 里 `0 > 强度` 才跳过弹簧，强度 = 0 时算出来的是「当前方向 + 速度 x dt」，等于不拉。已改成 -1。改后还没有实机数据。

### 准星不在屏幕正中心

游戏算准星方向的函数是 `0xC71C20`（`camera-get-dir-through-reticle` 调它），先用 `0xC725B0` 算准星的屏幕位置，再反投影。
准星位置（按 1920x1080）= (960, 540) + 瞄准组件里几组偏移之和，瞄准组件 = `[Player+0x3278]`：
`+0x08/+0x0C` 基础偏移（实测 **0, -45**），`+0x10/+0x14` 后座，`+0x18/+0x1C` 晃动（「Disable Reticle Sway」或「Disable Weapon Sway」开着时不加），`+0x20..+0x2C` 其他。
所以准星比屏幕中心高 45/1080（FOV 60 时约 1.55°）。量「瞄得准不准」要相对准星量，不能相对相机朝向。

### 实机数据（2026-12-08 第三轮，110 次锁定，逐帧记录在 logs/run4_aim.csv）

- 锁住以后很稳：一次 2.67 秒的锁定，举枪 63 毫秒从 10.6° 收到位，之后左右偏差 0.00～0.08°，上下恒定 +1.46°（就是上面说的准星偏移），整段波动 0.01°。
- 上下那个偏差在 8.8～42 米都是 1.34～1.51°，FOV 68 时 1.71°，随 FOV 等比变——是屏幕上的固定偏移，不是世界里的。
- 当时不准的真正原因：敌人头部关节的「世界坐标有效位」每秒有几帧是灭的（动画更新的间隙），程序把它当成「头读不到 → 目标丢了」，
  撤掉请求再重发，一次锁定只能维持 0.2～0.8 秒。已改：关节读不到的那一帧沿用 250 毫秒内读到过的；已经交给引擎的目标不再因为这个丢。改后还没有实机数据。

**查过但没用的：**

| 东西 | 结论 |
|---|---|
| `camera-aim-override-direction/point`（表在 `exe+0x3E019F0`，每项 0x30） | 1.6 里只有写入，读它的函数 `0x7FDB30` 没人调用，是死的 |
| `force-camera-aim-point`（开关 `exe+0x8F1D4F8`，坐标 `+0x8F1D500`） | 只在 `CameraControlZoom::InitializeDirection`（举枪那一下）用，不能持续跟 |
| 游戏自带的锁定瞄准 | 模式在 `exe+0x35C0C68`（`get-lock-on-mode`），没深入 |

其他可能用得上的原生函数：`camera-get-dir-through-reticle` `0x40AD00`、`player-is-aiming?` `0xCA12E0`、`npc-can-see?` `0x633000`。

**引擎函数只能在游戏自己的任务纤程上调**（读 `TEB->FiberData`），普通线程调会崩。
参考实现的做法：钩一个每帧都被任务调用的函数（GetPlayer），在里面排队执行。

## 9. 游戏自带的调试开关（武器类功能用的）

开发菜单里的勾选项绑的是全局 byte，零售版的武器代码照样读它们。找法：`tools/strref.py "<菜单项名字>"`，
名字旁边那条 `lea r8/r9, [全局]` 就是它绑的变量；`tools/xref.py <rva>` 看哪些函数在读。

| RVA | 菜单项 / 来源 | 默认 | 说明 |
|---|---|---|---|
| `0x4103B4D` | Infinite Ammo | 0 | 无限弹药。15 个函数在读 |
| `0x4103B4E` | 脚本函数 `set-player-infinite-ammo` | 0 | 同上，脚本用的那份 |
| `0x4103B50` | 脚本函数 `player-disallow-reload/f` | 0 | **禁止**换弹，别碰 |
| `0x4103B51` | No Reload | 0 | 不用换弹 |
| `0x4103B52` | 脚本函数 `player-no-reload` | 0 | 同上，脚本用的那份 |
| `0x4104A3F` | Enable Firearm Kickback | 1 | 写 0 = 不施加后座（`0xAE40CF` 处判断） |
| `0x4104A45` | Disable Camera Sway | 0 | |
| `0x4104A46` | Disable Reticle Sway | 0 | |
| `0x4104A47` | Disable Weapon Sway | 0 | 脚本函数 `player-disable-weapon-sway` 也写它 |
| `0x41049AC` | 脚本函数 `player-force-best-accuracy` | 0 | 强制最佳精度（`0xB980E1` 处跳过精度惩罚） |
| `0x4135141` | Infinite Weapon Health | 0 | 没用上 |

同一个菜单里还有 Invincible Player、Infinite Sprint、Infinite Crafting、Infinite Craftables，没查地址。
游戏自己的排行榜代码里有一句「Cheats enabled at some point. Score will not be recorded」。

**归设置系统管的变量不能只改变量本身。** Infinite Ammo 和 No Reload 这两个登记过默认值（`0xDC0CE0` 里 `SettingSetDefault`），
直接写成 1 会被设置系统按默认值改回 0：实测每 100 毫秒重写一次，3 秒里仍有 52% 的时间读到 0。
设置系统 = `exe+0x8D60110`（SettingsControl）：`+0x9600` 记录池基址，`+0x9990` 池容量（实测 716），每条 0xA0：
`+0x28` 管的变量地址，`+0x40` 自带数据（默认值存这），`+0x91` 标志（第 3 位 = 带数据），`+0x98` 键（默认值记录都是 `0x6FDA49EC83887CAF`）。
做法：在池里找到「变量地址 = 目标、带数据、键 = 默认键」的那条，把它的数据也改成目标值。改后 3 秒 19.7 万次采样全是目标值。
其余 5 个（后座、三个晃动、精度）池里没有记录，不归它管，直接写就稳。瞄准请求的启用位也是这样。

2026-12-08：程序把上面 7 个写成目标值并保持住，退出时全部写回原值（都回读核对过）；**实际开枪的效果还没人验证**。

## 10. 障碍判断：玩家的目标跟踪器

游戏为瞄准辅助给附近每个可瞄目标记了一条「从玩家这边看不看得见」，直接读，不用自己打射线。
脚本函数 `player-target-is-visible`（`0xCA8C80`）和 `object-on-screen-and-visible?`（`0x41BAD0`）读的就是它（查找 `0xD15FD0`、收集 `0xD16220`）。

- 跟踪器 `T = [Player+0x3270]`；`[T+0x5200]` = 条数（int）；记录从 `T` 开始排，每条 0xA0。
- 记录：`+0x18` 目标句柄 {节点, `+0x20` id}，`+0x28` 类型（1 = 角色），`+0x30` 起各部位编号，`+0x3F` 起各部位看不看得见，
  `+0x90` 部位数，`+0x94` 标志：第 1 位 = 记录有效，**第 0 位 = 看得见**。
- 实机（2026-12-08，打感染者）：运行记录里「看得见 / 被挡 / 没跟踪」随战斗变化，例如 2 个敌人 = 看得见 1 + 被挡 1，没跟踪一直是 0。
  **还没拿截图逐个对过**「被挡」是不是真的在墙后。

## 11. 零扩散

开火函数 `PlayerFire::UpdateFireQueue`（`0xB9AEE0`）从精度函数（开火控制器虚表 `+0xA0` = `0xB97FC0`）拿 4 个散布值填进子弹参数，
`ProcessWeapon` 算弹道的函数（虚表 `+0xC50` = `0x117E2A0`）里：散布 = (1 − 参数`+0x70`) × 参数`+0x74..0x80`，有一个大于 0 就调 `0x115E140` 在锥里随机偏。
两处补丁让这 4 个值恒为 0（共 12 字节，关功能 / 退出时写回原字节；原字节对不上就不打）：

| 地址 | 原指令 | 改成 |
|---|---|---|
| `0xB9B026` | `vmovups xmm7,[rax]`（C5 F8 10 38） | `vxorps xmm7,xmm7,xmm7`（C5 C0 57 FF） |
| `0xB9B07E` | `vmovss xmm0,[rax+0xE8]`（C5 FA 10 80 E8 00 00 00，散布下限） | `vxorps xmm0,xmm0,xmm0` + 4 字节 nop（C5 F8 57 C0 0F 1F 40 00） |

2026-12-08：补丁打上、回读一致，游戏正常开枪没崩；**散布是不是真的没了还没量过**。

## 12. 魔法子弹：武器上的「下一发初速度」

### 子弹怎么结算

- 开火走 `ProcessWeapon` 的 `0x118CEF0`（调用方 `0x115BF60`、`0x11D3610`）：先调虚表 `+0xC50`（`0x117E2A0`）算起点和方向，再生成子弹。
- 玩家的弹道 = 相机位置出发、穿过准星的那条线（实测子弹线离相机位置 7 毫米）；起点再沿方向往前挪到角色所在的平面（约 0.67 米）。
- **手枪这类枪开火当帧就结算**：抓到的 `ProjectileBulletInstant` 对象只活 3～26 毫秒，第一帧里 `+0x630` 就已经是命中点。
  对象字段：`+0x130` 起点，`+0x140` / `+0x150` 单位方向，`+0x630` 终点。所以「开枪以后怪动了」对这类枪不成立。
- 弹种定义里 `+0x00` 是子弹类型（sid）：0 = 当帧结算；`ProjectileBullet` = 有飞行时间；`ProjectileArrow` = 箭。`+0x94` = 弹速。
  实读：pistol-beretta 类型 0 / 500，rifle-vepr 类型 0 / 400，rifle-remington-bolt `ProjectileBullet` / 400，
  crossbow `ProjectileArrow` / 180，bow-ellie `ProjectileArrow` / 10，flamethrower 类型 0 / 40。
- 全局 `exe+0x4104ACB`（脚本函数 `player-projectile-bullet-use-hitscan/f`）= 强制玩家子弹当帧结算，默认 0，没用它（会改变命中时间）。

### 用的字段

武器对象上有一组一次性的值：`+0xF30`（byte，有没有）、`+0xF40`（4 个 float）。`0x118CEF0` 每发读一次、读完清零；
有的话 `0x117E2A0` 直接拿它当方向（自己归一化，优先级高于准星方向），生成子弹时拿它的**长度当弹速**（没有时用弹种的 `+0x94`）。
引擎自己也这么用：`0xBB554D`、`0xA8CA0F` 都是先写这两个字段再调开火（`0x118E430`），`0x118E76E` 写的是抛物线初速度。
（旁边还有 `+0xF50` / `+0xF60` / `+0xF70` 另一组一次性的值，没查是什么。）

程序的做法：锁着目标时每帧写 `+0xF40` = 单位方向 × 原弹速、`+0xF30` = 1；不锁 / 换枪 / 退出时把 `+0xF30` 清 0。
读到 `+0xF30` 从 1 变回 0 就知道游戏用掉了一发。纯写数据，不改代码、不注入。
松开瞄准键后不马上清：再留 500 毫秒、只跟原来的目标（扣扳机到 `0x118CEF0` 真正跑到之间隔着几帧，马上清的话那一发就按准星方向飞了）。

### 怎么找到当前武器和弹速

- 当前武器：开火控制器 `[Player+0x2F70]`（虚表 `exe+0x2CB0548`，`+0x3C8` 指回玩家）的 `+0xC0` 是武器句柄 {节点, `+0xC8` id}。没掏枪时是空的。
- 武器对象（类型 `ProcessWeapon`，虚表 `exe+0x2DB01A8`）：`+0x840` 武器名 sid，`+0xB28` 当前弹种 sid（0 = 默认）。
- 武器表 `[exe+0x4194D98]` → {int 个数（实测 172）, `+8` 排好序的武器名, `+0x10` 条目指针}；条目 `+0x10` = 武器定义，`+0x28` = 直接指定的弹种（常为空）。
  武器定义 `+0x00` → {int 个数, `+8` 弹种 sid 数组}（弓有 3 种）。查法见 `0x1163DA0`、`0x1184EE0`、`0x1185160`。
- 弹种名 → 定义：`ScriptManager::Lookup`（`0x1356D60`）。先查排序表 `[exe+0x82478F8]` → {条目（16 字节 {sid, 值}）, `+8` 个数}，
  再查哈希表：桶 `[exe+0x82476D8]`、桶数 `[exe+0x8247768]`，下标 = sid 低 32 位 % 桶数，节点 `+0` 下一个 / `+0x10` sid / `+0x18` 值。弹种都在哈希表里。

### 进程记录表（抓子弹对象用的）

所有 Process 的句柄节点排在一张表里，每条 0x60：`+0x00` / `+0x08` = Process*，`Process+0x80` 指回这条。玩家句柄节点（`exe+0x41227B0`）就在表里，
实测有效记录约 900 条、跨 240 KB。**对象会搬家**（同一个 id 几毫秒内换过 3 个地址），所以存句柄节点、每次从节点重新取对象。
`tools/projrec.py` 就是盯着这张表抓新生成的对象（每秒 2 万轮），把子弹活着期间的内存存下来。

### 还没做 / 没验证的

- 2026-12-08 写完时没有战斗，**魔法子弹还没实机验证**。看运行记录里的「魔法子弹：」行：武器 / 弹速认没认到、每次锁定改了几发、其中几发之后目标掉血。
- 有飞行时间的枪（`ProjectileBullet`，比如栓动步枪）现在是按目标速度**预判**落点，目标中途变向仍可能打空。
  要做到「飞行途中怪怎么动都中」得给飞行中的子弹改速度，需要先抓一批这种子弹的数据找位置 / 速度字段。
- 弓、弩（箭有下坠）、喷火器不改。

## 13. 拾取物 / 收藏品

类型登记（`0x14CC670` 的 931 处调用，整理在 `logs/static/process_types.json`）里和拾取有关的：

| 类型 | 父类 | 是什么 |
|---|---|---|
| `ItemPickup` | `ProcessPickup` ← `NdDrawableObject` | 物资：弹药、材料、瓶子砖块 |
| `HiddenTreasure` | `ProcessPickup` | 收藏品（引擎里叫 treasure） |
| `JournalTreasure` | `LookAtObject` ← `ConversationPiece` | 日记条目 |
| `UpgradeManualPickup` | `NdSimpleObject` | 训练手册 |

- 位置都是 `+0x130`。`ItemPickup`：`+0x640` 物品 sid，`+0x648` 数量（int）。物品编号是 0 的是切场景时还没摆好的，过一会儿就有了。
- 认出来的材料 sid：rag 布料、alcohol 酒精、canister 容器、blade 刀片、binding 捆绑物、explosive 爆炸物、bottle 瓶子、brick 砖块。
  弹药拾取物的物品 sid 就是弹种 sid（和武器表里的弹种对得上）。还有一种没认出名字的（`0xBE17B88BC9D41B25`，一次给 20 个）。
- 找对象的办法：扫进程记录表（第 12 节），按 `Process+0x48` 的类型 sid 挑。程序里每 0.5 秒扫一遍，约 0.3 毫秒。
- 2026-12-08：赴死之旅里实读到 41～53 个 `ItemPickup`；**赴死之旅里没有收藏品**，后三种类型没见过实物，位置偏移是按父类推的，没核实。

## 14. 弱点 / 护甲

- 引擎里搜不到「弱点」这类设定（weak point / weak spot / hit zone 都没有）。有的是：头部伤害加成、护甲件、角色的 vulnerability 状态（是「能不能被处决 / 抓」那一类，不是部位）。
- 护甲是单独的对象：`ProcessArmor`（← `NdMultiAttachable`）、打掉以后的 `ProcessBrokenArmor`；脚本函数有 `npc-armored`、`break-armor`、头盔 / 身体护甲的血量。没读过它们的字段。

## 15. 哪些枪的子弹有飞行时间

武器表 172 条里能查到弹种的 72 条：当帧结算 53 条（pistol-beretta 500、pistol-revolver-357 / taurus 375、rifle-vepr 400、flamethrower 40 …），
`ProjectileBullet`（有飞行时间）10 条（rifle-remington-bolt 400、pistol-revolver-owen-player 375，另 8 条武器名没认出来），
`ProjectileArrow` 15 条（bow-ellie、crossbow …）。括号里是弹速。

## 16. 参考资料（在 `reference/`，不进版本库）

- `reference/tlou2-coop`（GitHub Awperati/tlou2-coop，没写许可证）：局域网合作 mod，针对 v1.0.10402。
  `docs/ROADMAP.md`、`docs/kb/`、`config/offsets.ini`、`src/mod/game_bridge.cpp` 里有大量引擎事实。只当线索用，不抄代码。
- `reference/NdGameSdk`（GitHub VIPO777/NdGameSdk，MIT）：顽皮狗游戏的 mod SDK，有 T2R 的结构定义（`researching/regenny/t2r-pc.genny`）、开发菜单、调试绘制。
- 没找到现成的透视 / 自瞄成品；网上只有风灵月影等常规修改器（无敌、无限弹药）和 Paul44 的 CE 表（v1.2）。