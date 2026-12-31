# 常见问题与排查

**简体中文** | [English](en/TROUBLESHOOTING.md) · [首页](../README.md) · [实测结果](RESULTS.md) · [引擎适配](ENGINE_RE_NOTES.md) · [当前状态](STATUS.md)

从启动、资源挂载到界面显示逐层检查。先记录本次启动时间，避免把上一局保留的日志当成当前状态。安装和卸载命令见 [README](../README.md)。

## 已有其他 version.dll

Freight 与采用同名引导的补丁（包括 V3 Performance 标准安装）默认都位于游戏的 `binaries\version.dll`。Freight 自带的 [部署脚本](../deploy.ps1)会检查所有 `victoria3.exe` 进程（含其他目录启动的实例），遇到无法识别的 `version.dll` 或 `freight.dll` 会立即停止安装，**不会覆盖或串联其他引导**。退出游戏后先独立备份当前引导、已有的 `version.dll.ironroad-backup` 和 `freight` 目录，并记录哈希。

- 若决定改用 Freight，请先按原项目的卸载流程移除冲突引导、确认原有备份安全后再安装。引导与主体各自通过专属日志字符串识别；脚本用临时文件先更新主体再更新引导，中断时请分别核对两份哈希。卸载仅在 `version.dll` 位置空出且存在旧版 `version.dll.ironroad-backup` 时才恢复备份。
- **与 V3 Performance 串联共存（经由 V3 Performance 链式转发）**：完整步骤见 [README 与 V3 Performance 共存](../README.md#与-v3-performance-共存链式转发)。将玩家包中的 `version.dll` 改名为 `binaries\version_orig.dll`（或把自定义 `.dll` 名写入 `binaries\V3Performance\chain_dll.txt`；R312 主干 `overlay.cpp` 已支持安全读取该自定义文件名并防路径穿越）并与 `freight\` 文件夹一起复制到 `binaries\`，由 V3 Performance `v0.5.3`+ 标准玩家包的 `version.dll` 转发加载，并通过 `V3Performance\Play.exe` 启动；同时核对 `v3perf_error.log`（`stage=version_chain reason=chain_ready`）与 `freight\loader.log`（`error=0`）。若事后移除 Freight，请直接删除 `version_orig.dll` 与 `freight\freight.dll`（切勿只跑 `deploy.ps1 -Uninstall`，会遗留 `version_orig.dll` 导致每次启动报 `error=126`）。**当前限制**：(1) 仅搭配 V3 Performance 标准玩家版，与 **`-TaskTiming` 性能剖析构建严格不兼容**（双方挂钩相同的 `0x036AF950` 与 `0x00CB3DD0`）；(2) 未发布主干 R305–R311 已在 Steam 原目录配合 V3 Performance `0.5.4` 完成短程单机默认双开、切速与热切只读联跑（[实测](RESULTS.md#r305-经济修复与联合验证)），但**默认链固定推迟 9 秒初始化图形界面（仅在本机验证），且长期联合经济效果与自定义链名仍未完成实机验收**；(3) `proxy.cpp` 的 `GetFileVersionInfoByHandle` 64 位截断缺陷已在 `v0.1.1`+ 修复（旧 `v0.1` 二进制仍含该缺陷），试用前请备份 `binaries\` 与存档。
- v0.1 保留旧 `ironroad_arrow` 文件、启动器配置和播放集。若仍启用旧 Mod，请自行在启动器中停用。

## 市场里没有物流页

1. 对照[版本表](ENGINE_RE_NOTES.md)检查实际启动的 EXE、引导和主体。查看 `binaries\freight\loader.log`，常见加载错误 `126` 表示找不到模块，`193` 表示映像格式不正确。先查文件缺失、损坏和位数。
2. 查看同目录的 `freight.log`，确认本次运行的版本校验和 `native GUI` 挂载结果。未知版本应等待适配。`Insert` 只控制调试面板，不负责显示原版页签。
3. 使用 GORA UI+ 时查 `GORA market compatibility`。当前适配要求从目录挂载，`gui/00_gora_market_panel.gui` 精确匹配 1.4.9。编辑过的相关 Freight 界面文件、其他模板或压缩包可能不匹配。先在独立副本对比原版，再检查游戏的 `error.log` 和 `gui.log`。

## 有贸易量却看不到线

- 检查「显示」、搜索、分类及州的方向和海陆筛选。「单商品」模式要悬停市场商品行或点击州物流列，未选商品时地图为空。
- `--` 表示数据尚不可用。部分航线缺少可核实的岸端，系统只展示能定向的片段。零数量不绘制。参见[地图与货量](ARCHITECTURE.md)。
- 红色表示相对货量。接入度只计算可运输的目标，可能出现「供需缺口很大、接入度仍为 100%」。先查对手盘，再查收发两端与沿途州。
- 「收发端受限」表示起点或终点容量不足。另一端满载时扩建本州可能无效。同一条受限货流会计入两州的接入度，不能把这两笔合计成全市场缺口。

## 如何恢复只读

打开 `Insert → Diagnostics → Logistics Economy`，选择 `Read-only (off)` 可一键关闭两项经济写入并保存，选择 `Reset economy to defaults` 可恢复默认开启配置（`economy_beta=1`、`economy_settle=1`）。若要保留其他校准值，退出游戏后将 `freight.ini` 中 `economy_beta=0` 和 `economy_settle=0` 同时设好，使用无空格的 `key=value`，保存为 UTF-8 无 BOM。

没有旧配置时会按默认开启值运行，首次保存后才可能看到文件。重装前检查保留的设置，启动后核对 `freight.log` 的 `economy settings`。计划变为 `OFF` 表示不再按该计划写入。已经改变的经济和缓存不会保证立即复原。需要原始对照时使用原版存档副本。[停写观察](RESULTS.md#经济写入与停写)

## 修改了界面或颜色

在 `binaries\freight\` 下查看 `EDITING_RESOURCES.txt`。退出游戏后再编辑 `native-gui/gui/`、`native-gui/localization/` 和 `assets/gfx/`，重启生效。更新保留已修改文件，当前默认内容可在对应 `.defaults` 中对照。要恢复单个文件，先备份并把它移出编辑目录，重启再检查生成结果。不要直接编辑自动生成的 ZIP。

着色器外层脚本用 `#` 注释，HLSL 的 `Code` 块内用 `//`。遇到解析错误时检查 `error.log`，先定位第一条与该资源相关的错误。

## 日志速查与配置格式

| 文件（位于 `binaries\freight\`） | 行为与排查要点 |
|---|---|
| `loader.log` | 每次启动由 `version.dll` 追加一行加载结果，**不自动轮转**。Win32 错误 `126` 表示找不到 `freight.dll` 或依赖；`193` 表示映像损坏、位数不符或被安全软件/智能应用控制拦截。 |
| `freight.log` / `freight.old.log` | 缓冲写入（每 500 ms 或 32 KiB 刷盘，错误行立即刷盘）。启动时若 `freight.log` 超过 `8 MiB`，自动轮转覆盖 `freight.old.log`。优先核对版本校验、`native GUI` 挂载、`GORA market compatibility` 与 `economy settings`。 |
| `freight.ini` | 仅在首次于调试面板保存、手工新建或迁移旧配置后才生成。R312 主干解析器剥离首行 UTF-8 BOM、裁剪键值空白，并在 `economy_beta`/`economy_settle` 非法时 fail-closed 归零/关闭；为兼容已发布的 `v0.1.1`，手工编辑仍建议使用无空格 `key=value` 与 UTF-8 无 BOM。 |

反馈问题时请附游戏与 DLL 版本、界面模组、市场或州、商品、复现步骤和脱敏后的相关错误行。保留本机原始日志，勿公开上传个人路径或私人存档。
