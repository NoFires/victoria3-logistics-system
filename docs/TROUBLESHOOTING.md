# 常见问题与排查

从启动、资源挂载到界面显示逐层检查。先记录本次启动时间，避免把上一局保留的日志当成当前状态。安装和卸载命令见 [README](../README.md#安装与卸载)。

## 已有其他 version.dll

Freight 和使用同名引导的 V3 Performance 标准安装都占用游戏的 `binaries\version.dll`。现有部署脚本不会把两者串联。要保留当前引导生效，请先不要安装 Freight。

[部署脚本](../deploy.ps1)会检查所有 `victoria3.exe` 进程，包括其他目录启动的实例。退出游戏后先独立备份当前引导、已有的 `version.dll.ironroad-backup` 和 `freight` 目录，记录哈希。

- 安装遇到外来引导时，先备份到 `version.dll.ironroad-backup` 再替换。已有不同的备份或外来的 `freight.dll` 会中止安装。保留两份原件，先确认来源。
- 脚本先替换主体，再复制引导，中途失败应分别核对两份文件。卸载按 `Ironroad` 标记识别本项目文件，只有引导位置空出且备份存在时才将备份移回。升级旧 Freight 前应另存上一版双 DLL。
- 旧版启动器包的用户请留意，安装会在系统「文档」中的 `Paradox Interactive\Victoria 3\mod` 按文件名清理 `ironroad_arrow` 下的旧资源和 `ironroad_arrow.mod`。即便指定另一游戏根目录，也会检查这个用户目录。匹配旧条目时，[辅助脚本](../tools/Update-ModLoad.ps1)先备份再更新 `content_load.json`。卸载不还原这些旧资源。

## 市场里没有物流页

1. 对照[版本表](ENGINE_RE_NOTES.md)检查实际启动的 EXE、引导和主体。查看 `binaries\freight\loader.log`，常见加载错误 `126` 表示找不到模块，`193` 表示映像格式不正确。先查文件缺失、损坏和位数。
2. 查看同目录的 `freight.log`，确认本次运行的版本校验和 `native GUI` 挂载结果。未知版本应等待适配。`Insert` 只控制调试面板，不负责显示原版页签。
3. 使用 GORA UI+ 时查 `GORA market compatibility`。当前适配要求从目录挂载，`gui/00_gora_market_panel.gui` 精确匹配 1.4.9。编辑过的相关 Freight 界面文件、其他模板或压缩包可能不匹配。先在独立副本对比原版，再检查游戏的 `error.log` 和 `gui.log`。

## 有贸易量却看不到线

- 检查「显示」、搜索、分类及州的方向和海陆筛选。「单商品」模式要悬停市场商品行或点击州物流列，未选商品时地图为空。
- `--` 表示数据尚不可用。部分航线缺少可核实的岸端，系统只展示能定向的片段。零数量不绘制。参见[地图与货量](ARCHITECTURE.md)。
- 红色表示相对货量。接入度只计算可运输的目标，可能出现「供需缺口很大、接入度仍为 100%」。先查对手盘，再查收发两端与沿途州。
- 若提示「扩建当地铁路」，先比较两端可用容量。另一端满载时扩建本州可能无效。交叉过境还存在[容量分配问题](RESULTS.md#容量模型反例)。

## 如何恢复只读

打开 `Insert → Diagnostics → Economy Rewrite (MVP)`，选择 `Reset economy to read-only defaults` 可重置并保存全部经济设置。若要保留其他校准值，退出游戏后将 `freight.ini` 中 `economy_beta=0` 和 `economy_settle=0` 同时设好，使用无空格的 `key=value`，保存为 UTF-8 无 BOM。

没有旧配置时可以直接使用默认值，首次保存后才可能看到文件。重装前检查保留的设置，启动后核对 `freight.log` 的 `economy settings`。计划变为 `OFF` 表示不再按该计划写入。已经改变的经济和缓存不会保证立即复原。需要原始对照时使用试验前的存档副本。[停写观察](RESULTS.md#经济写入与停写)

## 修改了界面或颜色

在 `binaries\freight\` 下查看 `EDITING_RESOURCES.txt`。退出游戏后再编辑 `native-gui/gui/`、`native-gui/localization/` 和 `assets/gfx/`，重启生效。更新保留已修改文件，当前默认内容可在对应 `.defaults` 中对照。要恢复单个文件，先备份并把它移出编辑目录，重启再检查生成结果。不要直接编辑自动生成的 ZIP。

着色器外层脚本用 `#` 注释，HLSL 的 `Code` 块内用 `//`。遇到解析错误时检查 `error.log`，先定位第一条与该资源相关的错误。

反馈问题时请附游戏与 DLL 版本、界面模组、市场或州、商品、复现步骤和脱敏后的相关错误行。保留本机原始日志，勿公开上传个人路径或私人存档。
