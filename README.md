# tlou2-esp

《最后生还者 第二部 复刻版》（PC）单机辅助：透视 + 自瞄。外部程序，只读写游戏内存里的数据，不注入、不改代码。

## 为什么在这款游戏上做是 OK 的

- 纯单机游戏，没有官方联机对战；进程里没有任何反作弊（2026-12-08 核对过加载的模块）。
- 只影响自己这一局，不绕 DRM，不碰存档以外的文件。
- 唯一带排行榜的是赴死之旅的每日挑战，程序在那里整体停用。

## 功能

| 功能 | 状态 | 做法 |
|---|---|---|
| 透视：头部圆圈、骨架、血条、距离 | 可用，暂停画面核对过 | 读渲染相机、NpcManager、关节缓存、血量系统 |
| 死的不画、敌我区分 | 可用 | 游戏自己的血量判定和阵营位图 |
| 无限弹药、无需换弹、无后座力、超高精准度 | 开关已写进游戏，**开枪效果待确认** | 游戏自带的开发调试开关（Infinite Ammo、No Reload、Enable Firearm Kickback、强制最佳精度、三个晃动开关） |
| 自瞄 | 可用（实机确认过） | 往引擎的「瞄准请求」写目标句柄 + 头部挂点，由游戏的瞄准相机自己转 |
| 障碍判断 | 可用，**没拿截图逐个核对过** | 读游戏给瞄准辅助记的「看不看得见」；被挡的换颜色，自瞄默认不新锁被挡住的 |
| 零扩散 | 补丁已打上，**效果没量过** | 两处代码补丁（共 12 字节）把散布值恒置 0，关掉 / 退出时还原 |
| 拾取物透视：收藏品、物资 | 写完，**没对着实物核对过**；收藏品要进剧情关卡才有 | 扫引擎的进程记录表，按类型挑 `ItemPickup` / `HiddenTreasure` 等 |
| 静默瞄准 | 写完，**没实机验证**，默认关 | 镜头不动，只走魔法子弹那条路 |
| 魔法子弹 | 实机记录里生效（49 发改弹道，43 发后掉血） | 锁着目标时把武器的「下一发初速度」写成朝目标、原弹速；弓 / 弩 / 喷火器不改，有飞行时间的枪只是预判 |

只认 v1.6.10721.0105（PE 时间戳 `687DF976`）。版本对不上会提示并停用，要先按 docs/findings.md 第 1 节重新定位。

## 用法

1. 从 [Releases](https://github.com/GGGLHHH/tlou2-esp/releases) 下载 `tlou2_esp.exe`（只有这一个文件，不用安装）；或者自己编：`.\build.ps1`，产物 `build\Release\tlou2_esp.exe`。
2. 游戏开**无边框窗口**，进游戏后运行 exe。
3. `Insert` 开关菜单，`F6` 开关自瞄，`End` 退出。选目标默认「离人物最近」，菜单里可换成「离准星最近」。自瞄**按住鼠标右键**时生效（菜单里可换键），而且只在举枪时起作用。
4. 设置存在 exe 旁边的 `tlou2_esp.ini`，运行记录在 `tlou2_esp.log`。

命令行：`--no-menu` 启动时不弹菜单；`--quit` 让正在跑的实例退出；`--always-draw` 游戏不在前台也画（截图核对用）。

## 目录

```
src/        main（菜单 / 绘制 / 运行记录）、game（数据层 + 自瞄）、overlay（覆盖层和主题）、process、settings
docs/       findings.md（已核实的偏移和结构）、plan.md（分阶段计划）、script-natives.txt（引擎脚本函数全表）
tools/      逆向用的 Python 脚本：
            t2r.py / natives.py / resolve.py / disasm.py / xref.py   读磁盘上的 exe
            tlmem.py / live.py     对运行中的游戏只读核对（probe / npcs / jointdump / attach / verify / camjitter …）
            aimtest.py             自瞄通路的写入试验（会写游戏内存，结束时恢复）
            aimreport.py           分析自瞄逐帧记录
            projrec.py             只读：盯着引擎的进程记录表抓子弹对象，存下它活着期间的内存
            procs.py               只读：列出现在活着的对象（按类型），或打出某一类对象的字段
            shot.ps1 / composite.py  截游戏窗口和覆盖层（PrintWindow，不抢焦点）并合成
reference/  第三方开源参考（不进版本库）
logs/       截图和静态分析输出（不进版本库）
```

工具用 Python 是因为逆向阶段要快速试；成品是 C++ + ImGui 覆盖层。
Python 环境：`py -3.12 -m venv tools\.venv`，装 `numpy capstone pillow`。
读磁盘上 exe 的那几个脚本要知道游戏装在哪：设置环境变量 `TLOU2_EXE`，或者在 `tools/exe_path.txt` 里写一行 `tlou-ii.exe` 的完整路径（这个文件不进版本库）。

## 许可

MIT，见 [LICENSE](LICENSE)。`third_party/imgui` 是 Dear ImGui（MIT，许可文件在它自己的目录里）。
本仓库不包含任何游戏文件；游戏及其名称归各自的权利人所有。