# SArenaBuilder 2.0.0

面向 **Windows x64 · BDS 1.26.60.6 · LeviLamina 26.60.7** 的大型静态建筑导入、导出工具。作者：孙笑川。

原生 DLL，不依赖 LSE、行为包、资源包或命令方块。可选 HologramLib 26.60.8（API 0x012B00）用于向操作玩家显示约 12 秒的范围线框；不匹配时仍显示坐标。发行包不附带游戏、前置库或示例地图。

## 安装 / 从 1.0 升级

1. 先备份世界。若要撤销 1.0 的建筑，请先用旧版撤销；2.0 不读旧 JSON 撤销记录。
2. 正常关服。将原来的整个 mods/SArenaBuilder 移到 mods 外保存，尤其保留 structures 和 history。不要让 JS 版和 DLL 版同时加载。
3. 解压发行包，把 SArenaBuilder 目录放到 mods 下。确认 mods/SArenaBuilder/manifest.json 和同级 SArenaBuilder.dll 都在。
4. 把之前的 .mcstructure 文件复制到新目录的 structures 下。启动服务器，游戏内 OP 输入 /sbuild。后续增删结构文件只需重新打开菜单，无须重启；更换 DLL 仍建议关服操作。

## 使用

站到目标空地的底面中心，打开 /sbuild → 选择文件 → 旋转、镜像、施工层与空气处理 → 检查实际范围 → 确认。锁定的是选择文件时脚下的方块，可在确认前离开施工范围。先镜像再顺时针旋转；起止层从 1 开始，包含两端，保留相对于底面的原始高度。预览有效期 120 秒。

| 游戏内指令（仅 OP） | 用途 |
| --- | --- |
| /sbuild | 结构库、分页、进度和管理 |
| /sbuild status | 当前区域、写入、回读与冲突计数 |
| /sbuild cancel | 停止任务，不自动还原 |
| /sbuild resume | 按原维度、位置和方向继续最近中断的导入，需原文件 |
| /sbuild undo | 反向撤销最近一次实际写入，跳过与记录不符的方块 |
| /sbuild export | 以脚下为底面中心输入 X 宽、Y 高、Z 深，生成 structures/Export-时间戳.sgpk |

- **默认跳过空气**。含空气覆盖需要二次确认，会清理对应位置，原版 -1 空位及 structure_void 永远不写入。第三方 SGPK 的省略分片按空气处理，无法从已合并的数据中恢复空位语义。
- 一次一个任务。操作员离线或失去权限会中止。再次打开菜单可续建或撤销。撤销不限原操作者，但必须是同世界、同维度 OP。
- 开新任务并产生改动后会切换撤销入口。history-v2 保存二进制增量记录，先记后写；cache 是派生缓存。旧记录不自动删除。停服且确认不再需要时才清理。不要在任务执行过程中修改文件、撤销记录或施工区。
- 重启后不会擅自开工。以区域为检查点，未完成区域按日志重试，已完成区域不重复写。服务器异常掉电可能使世界存盘落后于记录；撤销不是全世界快照，不涵盖计划刻、掉落、实体、物理连锁变化。**大型施工前备份世界。**
- 仅变换支持的方向状态（楼梯、常见水平朝向、柱轴等）。不支持任意组合方块或红石机器的无损旋转。不确定时先在副本验证。

## 文件与运行边界

支持未压缩小端 .mcstructure（format 1/2），以及 [StructGenPack](https://github.com/Cascatelle/StructGenPack) 1.2 的单建筑、空气为默认项的基岩静态 SGPK。按段校验 CRC32 并解压，支持分块编码和单包内的整条模式；每段解压后不超过 16 MiB。横向各 ≤4096，高度 ≤384，总体积 ≤536,870,912，源文件 ≤4 GiB，实际还受世界高度、调色板和磁盘空间限制。超大整条包请重新分块。

- 不导入实体、方块实体、容器物品、附加液体层、命令方块等；目标位置发现受保护方块会停止。区块未就绪不写入。请确保允许执行 tickingarea，有可用名额。插件保留临时名 SArenaBuilder_v2_import。
- NBT 转换按条带读取，重排数组上限 8 MiB；首次生成约 512 KiB 原始数据一包的缓存，按源文件长度和 CRC32 复用。再次打开会在后台校验文件内容。索引、调色板、解压数据、施工记录另占内存。外部 .sgpk 在写入前逐片预检。
- 单个 FIFO 工作线程负责文件转换、预读、解压和增量日志。MCAPI 留在主线程，通过 BlockSource 逐格放置并回读，最多预取两片（含当前片）。每组至多固定 4×4 个世界区块，导出使用临时磁盘空间。
- 根据 tick 间隔平滑估算 TPS，按 19.5 / 18 / 16 / 14 分档，上限分别为 2048 / 1024 / 512 / 128 格每 tick，低于 14 暂停。施工循环约 4 ms 软预算，不保证区块生成或单次游戏调用不超时。

## 本地构建

Windows x64，Visual Studio 2022、xmake 3.1。使用与目标服务端匹配的 LL 26.60.7 SDK。可选通过 --hologram_include 指向含 hologramlib/HologramLib.h 的 include 目录。没有本地 SDK 时可通过 xmake 包获取 LL；本次验证使用预备好的官方 SDK。

```powershell
xmake f -y -a x64 -m release --levilamina_sdk=C:\SDK\LL26.60.7 --hologram_include=C:\SDK\HologramLib\include --fixture=n
xmake -y SArenaBuilder
xmake -y streamtest
```

发行文件在 bin/SArenaBuilder，仅分发 DLL 和 manifest。第三方声明见 NOTICE.md 与 vendor/sgpk/LICENSE。

## 验证

开发测试使用独立 BDS 世界。真实结构回读：竞技场 84,120 格（中断、重启、续建、撤销），现代城 502,244 格，九黎城 367,263 格。另测竞技场 X 镜像后顺时针旋转 90°，从游戏导出后用上游读取器比对了 1,093,300 个位置和对应方块状态。发行构建通过启动、命令注册、正常停服检查。未用真人客户端验证 GUI 和可选线框。

tests/interop.py 第一个参数是 StructGenPack 源码目录，之后可传本项目测试用的 format 2 建筑路径。tests/fixture.mjs 和 roundtrip.py 仅供独立测试服使用，需另备测试世界、测试建筑及上游源码。不要在正式服务器打开 fixture 编译选项。
