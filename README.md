<div align="center">

# Victoria 3 Logistics System

**简体中文** | [English](README.en.md)

**《维多利亚 3》`1.15.3` 原生面板物流可视化与可选经济实验扩展（Windows x64）**<br>
*Native-UI freight visualization, map flow arrows, and opt-in logistics economy prototype for Victoria 3 `1.15.3`*

[![Release](https://img.shields.io/github/v/release/NoFires/victoria3-logistics-system?label=Release&color=blue)](https://github.com/NoFires/victoria3-logistics-system/releases/latest)
[![Game](https://img.shields.io/badge/Victoria%203-1.15.3%20Steam%20Win64-informational)](#安装与卸载)
[![Default Mode](https://img.shields.io/badge/Default-Read--Only-brightgreen)](#实验性经济选项与兼容性)

[下载最新玩家包](https://github.com/NoFires/victoria3-logistics-system/releases/latest) · [在游戏里看什么](#在游戏里看什么) · [安装与卸载](#安装与卸载) · [与 V3 Performance 共存](#与-v3-performance-共存链式转发) · [经济选项与兼容性](#实验性经济选项与兼容性) · [报错排查与日志反馈](#报错排查与日志反馈) · [核心机制](#核心机制与发布包) · [更新记录](docs/CHANGELOG.md) · [开发者指南](#开发者指南)

</div>

---

Victoria 3 Logistics System 在《维多利亚 3》的原版市场与州面板里接入「物流」视图，并通过游戏原生 `CArrow` 渲染货流路线，让你从一件商品追到它经过的铁路、河流和港口。国际贸易沿用游戏记录与原版选路，国内货流由模型按同市场州供需与当前可用连接分配。**默认只读，运行游戏无需 Python、外部启动器 Mod 或播放集条目。**

**首次安装请先看[安装与卸载](#安装与卸载)**。关闭游戏和启动器，先检查 `binaries\` 中是否已有其他项目的 `version.dll`，切勿直接覆盖。

> [!WARNING]
> **默认只读设置（`economy_beta=0`、`economy_settle=0`）不改动游戏经济。** 实验性的价格影响与本地运力结算会改变经济状态；在一次 `1.15.3` 单机实测中，**关闭两项 50 个游戏日后仍有 100 州的价格影响缓存与原版修正不一致**，无法承诺停用或卸载后立即复原。如需试验经济写入，请务必仅在存档副本上测试。

## 在游戏里看什么

| 想知道什么 | 在哪里看 | 怎么解读 |
|---|---|---|
| 煤炭从哪里进来 | 州 → 本地价格 → 点击煤炭行的「物流」→ 输入 | 绿色为输入，橙色为输出。切换海路和陆路可分段查看同一条路线。 |
| 哪些路最繁忙 | 市场 → 物流 → 热度 | 按全市场最大区段货量分五档（`20% / 40% / 60% / 80%`），红色表示相对全市场货量较大；判断是否拥堵还要看接入度。 |
| 一类商品占了多少运输量 | 市场 → 物流 → 搜索或分类 | 贸易量卡跟随筛选，商品占比始终以全市场为分母。悬停只临时改变地图显示。 |
| 缺货时该查哪一环 | 悬停市场或州的「物流接入度」 | 分开列出供需缺口、断路、海运上限、收发端容量和过境容量五项原因。扩建铁路前先比较收发两端的剩余运力。 |

- **线宽与图例**：线宽按正的区段商品数量分八档（阈值 `10 / 50 / 200 / 500 / 2,000 / 5,000 / 20,000`，相对宽度 `0.5` 到 `6`），零数量与未满足需求不加宽。单商品模式采用稳定商品配色，净流向决定箭头（双向等量时不画单向标记）。
- **几何与单位**：缺失可核实岸端时只绘制能确定方向的片段，不补造直线，同时保留已知货量。`MU` 为已铺铁路的地图长度单位（不含未建铁路样条），`--` 表示数据尚不可用。详见[架构与货流口径](docs/ARCHITECTURE.md)。

### v0.1 实测范围与已知限制

下表汇总当前公开版本 **`v0.1`（R301）** 在 Steam Windows x64 `1.15.3` 上的实际验证范围与尚未通过或未覆盖的限制，详见[实测结果](docs/RESULTS.md)与[当前优先级](docs/STATUS.md)。

| 场景 | 已验证范围 | 已知限制与待补验项 |
|---|---|---|
| **原版 `1.15.3` 市场与州面板**<br>1836 年大不列颠存档副本，默认只读 | 采集 `1,156` 州、`54` 种商品；市场提交 `210` 条线路；搜索「谷物」并清空为 `210 → 41 → 210`（复用 `0` 新增上传）；东盎格利亚州视图 `172` 条，独立桌面 GPU 读回确认面板与箭头可见 | 仅覆盖单个存档的短程运行；更多第三方界面覆盖组合未验 |
| **同档重载与短程模拟**<br>连续推进 48 个游戏小时 | 重载同一存档后世界 `1 → 2` 重新采集并提交 `210` 条；模拟 48 小时后快照更新至版本 4，正常退出（退出码 `0`）；9 项受保护输入哈希不变 | 跨档切换、真实 DXGI 设备丢失与恢复（A24）尚未实机验证 |
| **容量分配与离线回归**<br>R301 离线套件与沙箱测试 | `779` 项容量断言 + `36,000` 个随机网络（`341,534` 条流，种子 `2026123001`）通过；中英文提示、过期计划丢弃、嵌入资源与部署冲突/升级/回滚沙箱回归通过 | R301 消除 `18 → 0` 条有余量却未满足线路，但离线首次计算中位耗时上升 `+12.8%`（`316.70 → 357.10 ms`）；任意复杂环网的全局最优性未证明 |
| **GORA UI+ `1.4.9` 与海路片段** | `v0.1` 通过目录挂载 `1.4.9` 精确模板回归；缺失岸端时仅画可定向片段、不补造伪直线 | 完整四模实机运行停留在较早 R299 主体（`e76df7cc…`）；部分航线缺岸端问题（A12）待继续定位 |
| **性能（A25）与实验经济**<br>R299 同口径实机观测 | R299 三对 65 秒以上对比中，模拟速度降幅 `< 0.04%`（低于 `5%` 阈值）；3B 额外运力买单峰值占州销售额 `1.5182%`（`< 2%`、超卖 `0`） | **A25 未通过**（地图阶段 P95 增量 `+3.72` 至 `+7.86 ms`，超出 `<= 2 ms` 目标，且缺少有效前台 Present 样本）；关闭经济写入 50 日后仍有 `100` 州存在价格缓存残差；十年实机经济验收未运行 |

[完整实测记录](docs/RESULTS.md) · [验收规程 A01–A27](docs/BENCHMARKING.md) · [当前开发优先级](docs/STATUS.md)

## 设计原则

- **原版界面优先，无需启动器 Mod**。在游戏 VFS 冻结前挂载本地派生界面与资源，复用原版搜索、分类、排序、右键与商品详情。ImGui 调试面板默认关闭，正常游玩无需打开。
- **默认只读，筛选不改底层数据**。经济写入开关默认双关；搜索、分类、排序、悬停、隐藏线路只改变当前视图，不会反写分配结果或经济状态。
- **国际原版与国内模型分账**。国际贸易沿用原版逐州出口记录与原版所选航线，国内货流明确标示为同市场模型分配；零数量、未知数量与缺几何分开表达，不伪造直线。
- **严格版本校验与单机写入守卫**。仅在运行时加载，不改写游戏原文件；启动时校验 `victoria3.exe` 精确 SHA-256 与入口字节签名，不匹配自动停用挂钩；多人联机或无法确认单机状态时一律拒绝经济写入。

## 安装与卸载

适用于 **Steam 版《维多利亚 3》`1.15.3`（Windows x64）**。操作前请退出所有 Victoria 3 进程和 Paradox 启动器。

> [!IMPORTANT]
> **先检查 `binaries\` 目录，切勿覆盖已有的第三方 `version.dll`。** 若目录中已安装 V3 Performance 或其他同名引导，安装脚本会主动中止以保护原文件。如果此前启用过早期的 `ironroad_arrow` 启动器 Mod，请自行在启动器中停用。

### 安装前检查与 version.dll 共存

打开游戏根目录下的 `binaries\`（在 Steam 库右键游戏 →「管理 → 浏览本地文件」），核对现有状态：

| 当前 `binaries\` 状态 | 处理方式 | 说明 |
|---|---|---|
| 首次安装，目录中没有 `version.dll` | 按下方[安装步骤](#安装步骤)运行 `deploy.ps1` | 写入 `version.dll` 与 `freight\freight.dll` |
| 已安装旧版 Freight 的 `version.dll` | 直接用新版包运行 `deploy.ps1` 升级 | 自动保留 `freight.ini`、日志与用户编辑资源 |
| 已有 **V3 Performance** | 通过 V3 Performance 链式转发串联 | 见下方[与 V3 Performance 共存（链式转发）](#与-v3-performance-共存链式转发)，请勿直接覆盖 |
| 已有其他第三方 `version.dll` | **不要覆盖，先查明来源并备份** | 查阅[冲突及备份指南](docs/TROUBLESHOOTING.md#已有其他-versiondll) |

### 安装步骤

1. 打开 [v0.1 发布页](https://github.com/NoFires/victoria3-logistics-system/releases/tag/v0.1)，在 **Assets** 下下载 `Victoria3-Logistics-System-v0.1-win64.zip`，完整解压到游戏目录之外。核对[适配版本与文件 SHA-256](docs/ENGINE_RE_NOTES.md)（源码仓库不含 `dist\`，从源码使用请先按[贡献指南](docs/CONTRIBUTING.md)构建）。
2. 关闭所有 `victoria3.exe` 进程和 Paradox 启动器。停用旧版 `ironroad_arrow` 启动器 Mod（如有）。
3. 在解压后包含 `deploy.ps1` 与 `dist\` 的目录打开 PowerShell，将 `$game` 替换为包含 `binaries\` 的实际游戏根目录并运行：

```powershell
$game = "${env:ProgramFiles(x86)}\Steam\steamapps\common\Victoria 3"
powershell -ExecutionPolicy Bypass -File .\deploy.ps1 -GameRoot $game
```

4. 安装并首次运行后，`binaries\` 结构如下（`victoria3.exe` 为游戏原有文件，除两个 DLL 外其余文件均由主体在 `binaries\freight\` 内自动维护）：

```text
Victoria 3\binaries\
├── victoria3.exe
├── version.dll                    # Freight 引导（转发系统 version.dll 导出）
└── freight\
    ├── freight.dll                # Freight 主体（内嵌 GUI、着色器与基础地图数据）
    ├── loader.log                 # 引导加载日志（运行时生成）
    ├── freight.log                # 主体运行日志（超过 8 MiB 轮转为 freight.old.log）
    ├── freight.ini                # 可选配置（首次保存或手动创建前不存在，默认只读）
    ├── EDITING_RESOURCES.txt      # 可编辑资源说明（运行时自动生成）
    ├── assets\                    # 可编辑箭头与着色器（含 .defaults 默认备份）
    ├── native-gui\                # 本地派生的原版 GUI 与中英文本地化（含 .defaults）
    └── data\ & *.zip              # 自动释放的只读数据与内容寻址 VFS 缓存包
```

### 与 V3 Performance 共存（链式转发）

[V3 Performance](https://github.com/NoFires/victoria3-performance-improvement) 与本项目默认都占用 `binaries\version.dll`。Freight 自带的 `deploy.ps1` 遇到外来 `version.dll` 会主动停止、不做串联；如需同时启用两者，应使用 **V3 Performance（`v0.5.3` 及以上标准玩家包）内置的链式转发** 来代为加载 Freight（Freight 的引导会按自身所在目录解析 `freight\freight.dll`，改名后仍可定位主体）。

操作前请先关闭游戏与启动器，并在游戏目录外备份 `binaries\` 原有文件与存档：

1. **尚未安装 V3 Performance（推荐顺序：先装 Freight，再装 V3 Performance）**
   - 先按上方[安装步骤](#安装步骤)运行 Freight 的 `deploy.ps1`，安装 `binaries\version.dll` 和 `binaries\freight\freight.dll`。
   - 将 Freight 的 `binaries\version.dll` 改名为 **`binaries\version_orig.dll`**（若想用其他文件名，也可改名为如 `freight_version.dll`，并在 `binaries\V3Performance\chain_dll.txt` 中写该单行 `.dll` 文件名；若从 V3 Performance 源码部署，可直接运行 `./deploy.ps1 -GameDir "<Victoria 3>\binaries" -ChainName version_orig.dll`）。
   - 将 V3 Performance 标准发布包中的 `version.dll` 和整个 `V3Performance\` 文件夹复制到 `binaries\`，**切勿覆盖** `version_orig.dll` 或 `freight\`。
2. **已经安装了 V3 Performance（再补装 Freight）**
   - **不要直接运行 Freight 的 `deploy.ps1`**（检测到 V3 Performance 的 `version.dll` 会中止安装）。
   - 从解压后的 Freight 玩家包中手工复制两份 DLL：将 `dist\version.dll` 复制为 **`binaries\version_orig.dll`**（若 `version_orig.dll` 已被其他组件占用，请另起安全 `.dll` 文件名并写入 `binaries\V3Performance\chain_dll.txt`），再将 `dist\freight\freight.dll` 复制到 **`binaries\freight\freight.dll`**。
3. **合并后的 `binaries\` 目录结构**

```text
Victoria 3\binaries\
├── victoria3.exe
├── version.dll                    # V3 Performance 引导（负责链式转发）
├── version_orig.dll               # Freight 引导（由 Freight 的 dist\version.dll 改名而来）
├── V3Performance\
│   ├── Play.exe                   # 由此启动以同时启用 V3 Performance 与 Freight
│   ├── V3Performance.dll          # 其余 V3 Performance 模块及 v3perf_error.log
│   └── ...
└── freight\
    ├── freight.dll                # Freight 主体
    ├── loader.log                 # Freight 引导日志
    └── freight.log                # Freight 主体日志
```

4. **启动与双日志核对**
   - 双击 **`binaries\V3Performance\Play.exe`** 启动游戏（两者同时生效；若不走 `Play.exe` 直接从 Steam 启动，V3 Performance 引导仍会转发 `version_orig.dll`，此时仅 Freight 加载）。
   - 核对 `binaries\V3Performance\v3perf_error.log`：同一次启动中应看到 `stage=runtime reason=session_active`，以及相同 `pid` 的 **`stage=version_chain reason=chain_ready`**（`partner_exports=17`）。
   - 核对 `binaries\freight\loader.log`（出现 `loaded freight.dll (error=0)`）与 `binaries\freight\freight.log`（出现 `native GUI archive mounted`），并在游戏内确认市场「物流」页签正常显示。
5. **链式共存下的卸载与升级注意**
   - 仅移除 Freight 时，**不要只跑 Freight 的 `deploy.ps1 -Uninstall`**（它会删掉 `binaries\freight\freight.dll` 却留下 `binaries\version_orig.dll`，导致下次启动每次都记 `error=126`）；请一并删除 `binaries\version_orig.dll`（及自建的 `chain_dll.txt`）与 `binaries\freight\freight.dll`。
   - 若先按 V3 Performance 文档卸载性能补丁并将 `version_orig.dll` 改回 `version.dll`，Freight 即恢复独立运行。

> [!WARNING]
> **共存前置条件与当前限制**：
> - **仅搭配 V3 Performance 标准玩家版**：Freight 与 V3 Performance 的 **`-TaskTiming` 性能剖析构建严格不兼容**（双方在 `0x036AF950` / `0x00CB3DD0` 存在重叠入口挂钩）。
> - **保持 Freight 默认只读**：请确保 `economy_beta=0`、`economy_settle=0`；实验性经济写入与 V3 Performance 的组合未经验证。
> - **当前尚未完成实机共存验收**：静态交叉检查确认与标准版无 RVA/DXGI 冲突，但双方启动期独立 MinHook 并发尚未实机验证，且 Freight `v0.1` 的 `version.dll`（`proxy.cpp`）在 `GetFileVersionInfoByHandle` 转发声明中存在已知 64 位参数截断缺陷（仅在有代码调用该导出时触发）。详见[已有其他 version.dll](docs/TROUBLESHOOTING.md#已有其他-versiondll)。

### 启动与验证

1. 像平时一样通过 Steam 或 Paradox 启动器启动《维多利亚 3》（无需额外启动器或启动参数）。
2. 进入存档后打开**市场**面板，确认出现 **「物流」**（英文界面为 **Logistics**）页签；打开任意州面板的「本地价格」，确认商品行出现物流入口。
3. 如需核对加载状态：
   - 打开 `binaries\freight\loader.log`，确认末尾出现 `loaded freight.dll (error=0)`。
   - 打开 `binaries\freight\freight.log`，按本次启动时间戳确认包含 `native GUI archive mounted` 以及 `economy settings`（默认 `beta=0`、`settle=0`）。
   - `Insert` 键用于切换可选的 ImGui 诊断面板，默认关闭，正常游玩无需打开。

### 升级与卸载

退出游戏和 Paradox 启动器后，在解压目录使用相同的 `$game` 运行卸载命令：

```powershell
$game = "${env:ProgramFiles(x86)}\Steam\steamapps\common\Victoria 3"
powershell -ExecutionPolicy Bypass -File .\deploy.ps1 -GameRoot $game -Uninstall
```

- 卸载仅移除 Freight 自己的 `binaries\version.dll` 与 `binaries\freight\freight.dll`。
- 若引导位置空出且存在 Freight 此前创建的 `version.dll.ironroad-backup`，脚本会自动放回原引导。
- `binaries\freight\` 中的配置（`freight.ini`）、日志、可编辑资源与缓存会被保留；重装或升级会沿用已有设置。如需彻底清理，请在卸载并备份所需文件后手动移走 `binaries\freight\`。

## 实验性经济选项与兼容性

经济写入**默认双关**。首次运行未保存配置时不存在 `binaries\freight\freight.ini`，主体直接按只读默认值运行。如需调整，请先退出游戏，再以 **UTF-8 无 BOM**、无空格的 `key=value` 格式编辑 `binaries\freight\freight.ini`：

```ini
economy_beta=0
economy_settle=0
```

### freight.ini 配置项

`freight.ini` 中的六个实验性经济键由 [native_economy_write.h](native/src/native_economy_write.h) 解析（非法值自动回退默认）：

| 配置键 | 默认值 | 有效范围 | 作用 |
|---|---:|---|---|
| `economy_beta` | `0` | `0`–`1` | 阶段 2B 价格影响权重；`> 0` 时启用价格影响写入 |
| `economy_settle` | `0` | 仅 `1` 开启 | 阶段 3B 本地运力（`transportation`）额外买单开关，与 `economy_beta` 独立 |
| `economy_k1` | `20` | `>= 0` | 非铁路净基础设施转免费基础运力的系数（`0` 关闭免费基础池） |
| `economy_c_trans` | `0.05` | `0.01`–`100` | 每单位铁路货流消耗的运力（`k2 = 1 / economy_c_trans`） |
| `economy_impact_min` | `0.15` | `0`–`1` | 价格影响下限因子（实际下限为 `beta × economy_impact_min`） |
| `economy_max_la_step` | `0.10` | `0.01`–`1` | 每次快照允许的最大物流接入度（LA）阻尼步长 |

- **一键恢复只读**：游戏内按 `Insert` → `Diagnostics` → `Economy Rewrite (MVP)` → `Reset economy to read-only defaults` 可立即重置并保存默认配置；也可退出游戏后手动将 `economy_beta=0` 与 `economy_settle=0` 同时置零。详见[如何恢复只读](docs/TROUBLESHOOTING.md#如何恢复只读)与[经济设计](docs/ECONOMY_DESIGN.md)。
- **写入保护**：双关时不挂载经济写钩子；启用任一项后，若处于多人联机或无法确认单机状态一律拒写，且方案 3B 额外买单价值严格限制在州建筑销售总值的 `2%` 以下。界面筛选、悬停与隐藏线路不会切换经济开关。

### 模组与游戏版本兼容性

- **原版 `1.15.3`（Steam Windows x64）**：已完成 `v0.1` 短程实机检查。遇到其他游戏版本或修改过的 `victoria3.exe` 时，主体会因 SHA-256 不匹配自动停用原生挂钩与经济写入。
- **GORA UI+ `1.4.9`**：仅在目录挂载（非压缩包）且 `gui/00_gora_market_panel.gui` 内容与 `1.4.9` 精确匹配、同时未手工修改 Freight 衍生 `native-gui\` 时启用单文件兼容包。最终 `v0.1` 主体已通过模板回归，完整四模实机测试仍需使用 `v0.1` 复验。
- **多人联机**：可视化尚未经双机联机验证；经济写入钩子在联机或单机身份不明时硬性拒写。
- **其他界面覆盖与改图 Mod**：需按[验收规程](docs/BENCHMARKING.md)单独验证。

## 报错排查与日志反馈

排查时先记录本次启动时间，依次检查 `<Victoria 3>\binaries\freight\loader.log`、`freight.log` 以及游戏用户目录的 `error.log` / `gui.log`。

| 现象或日志关键词 | 含义与自查方式 |
|---|---|
| `Another version.dll is installed` | `binaries\` 已有其他项目的 `version.dll`（如 V3 Performance）。脚本已自动中止且未改写原文件，如需串联见[与 V3 Performance 共存](#与-v3-performance-共存链式转发)或[已有其他 version.dll](docs/TROUBLESHOOTING.md#已有其他-versiondll)。 |
| `loader.log` 报 `error=126` 或 `error=193` | `126` 表示找不到 `binaries\freight\freight.dll` 或依赖；`193` 表示映像损坏、位数不符或被安全软件拦截。核对文件完整性、SHA-256 与安全中心保护历史。 |
| `unsupported Victoria 3 build` 或市场缺少「物流」页 | 本机 `victoria3.exe` 与 Steam `1.15.3`（`e7fe351a…`）不符，或 `freight.log` 中 `native GUI` 挂载失败。核对游戏版本、文件哈希与日志首条错误。 |
| `GORA market compatibility disabled` | GORA UI+ 非目录挂载 `1.4.9`、模板已改动或本地 `native-gui\` 被编辑。先在独立副本对比原版并检查游戏 `error.log` / `gui.log`。 |
| 有贸易量但地图上看不到线 | 检查「显示」开关、搜索/分类与州方向/海陆筛选；「单商品」模式需悬停市场商品行或点击州物流列。`--` 表示数据暂不可用，缺岸端航线仅绘制可定向片段。 |
| 关闭经济选项后价格未立即复原 | 确认 `freight.ini` 无 BOM 且无多余空格、`economy_beta=0` 与 `economy_settle=0` 同时生效并在 `freight.log` 中显示计划 `OFF`。缓存残差不会立即清零，请对照试验前存档副本。 |
| 自定义界面或颜色出错 | 检查 `binaries\freight\EDITING_RESOURCES.txt` 与对应 `.defaults\`，仅在游戏关闭后编辑明文文件，切勿直接编辑自动生成的 `.zip` 缓存。 |

详见[常见问题与排查](docs/TROUBLESHOOTING.md)。如仍无法解决，请通过 [GitHub Issues](https://github.com/NoFires/victoria3-logistics-system/issues/new?template=bug_report.md) 提交报告，附上游戏与 DLL 版本、界面/地图 Mod、`freight.ini` 经济设置、复现步骤以及脱敏后的日志片段。

<details>
<summary>日志轮转、调试面板与隐私说明</summary>

- `binaries\freight\loader.log` 记录 `version.dll` 引导加载 `freight.dll` 的结果与 Win32 错误码（不自动轮转）。
- `binaries\freight\freight.log` 采用缓冲写入（每 `500 ms` 或满 `32 KiB` 刷盘，错误级别立即刷盘），启动时若超过 **`8 MiB`** 会自动轮转为 `freight.old.log`。
- `Insert` 键仅控制可选的 ImGui 诊断面板（默认隐藏），不控制原版市场/州「物流」页签。
- 反馈日志前请遮盖个人路径与用户名，勿公开上传私人存档或原始转储文件。

</details>

## 常见问题（FAQ）

<details>
<summary><b>启用后会改变游戏玩法、数值或破坏存档吗？</b></summary>

默认配置（`economy_beta=0`、`economy_settle=0`）完全只读，不安装经济写钩子，也不修改游戏原文件或存档。只有主动在 `freight.ini` 或调试面板中开启实验性经济选项时才会写入价格影响或本地运力买单；开启前请备份存档，详见[停写观察](docs/RESULTS.md#经济写入与停写)。

</details>

<details>
<summary><b>如何与 V3 Performance 性能补丁一起使用？</b></summary>

两者默认都占用 `binaries\version.dll`，请通过 **V3 Performance 标准玩家版内置的链式转发**串联：将 Freight 的 `dist\version.dll` 改名为 `binaries\version_orig.dll`（或写入 `binaries\V3Performance\chain_dll.txt`）、放入 `binaries\freight\freight.dll`，再使用 V3 Performance 的 `version.dll` 与 `Play.exe` 启动。完整步骤、双日志核对方式及前置限制（仅限标准版、需保持 Freight 默认只读、且 `v0.1` 尚待实机共存验收）见[与 V3 Performance 共存（链式转发）](#与-v3-performance-共存链式转发)。

</details>

<details>
<summary><b>为什么有供需缺口时「物流接入度」仍显示 100%，或者在本州扩建铁路后提示没变？</b></summary>

物流接入度 `LA` 仅以**可运输目标**（总收发目标减去供需缺口）为分母，避免对纯粹的产能不足或无买家重复扣分；因此缺货严重时接入度仍可能为 `100%`。同理，「收发端受限」反映的是起点与终点中较紧的一端容量不足，若对端已满载，扩建本州铁路无法提升承运量——扩建前请先按提示比较两端剩余运力。

</details>

<details>
<summary><b>如何自定义箭头颜色、着色器或界面文案？</b></summary>

先关闭游戏，阅读 `binaries\freight\EDITING_RESOURCES.txt`，直接编辑 `binaries\freight\native-gui\gui\`、`native-gui\localization\`、`assets\gfx\models\military\ironroad_arrows.asset` 或 `assets\gfx\FX\ironroad_building_flow.shader`，重启游戏即自动重新打包挂载。你的修改在升级时会被保留，官方默认版本始终保存在同级的 `.defaults\` 目录中供对照或还原（移出已改文件后重启即可重新生成默认文件）。

</details>

## 核心机制与发布包

| 模块 | 职责与实现要点 | 对应文档 |
|---|---|---|
| **引导与 VFS 挂载** | `version.dll` 转发 17 个系统导出并加载 `freight\freight.dll`；主体在 `MountData` 阶段（VFS 冻结前）挂载内嵌箭头、着色器与本地派生原版 GUI | [架构与货流口径](docs/ARCHITECTURE.md) |
| **国际贸易还原** | 读取原版逐州出口记录与原版所选航线（`1.15.3` 按交易方国家选路），保持 `1` 商品单位 = `100,000` 定点单位，不以静态图重算海路 | [架构与货流口径](docs/ARCHITECTURE.md) |
| **国内货流与容量求解** | 同市场、同商品最小费用最大流分解国内货流（陆地/铁路/海运/内河与沿岸/港内接驳分费率）；容量层按非铁路净基建与可用运力拆分收发优先（P1）与过境（P2） | [经济设计](docs/ECONOMY_DESIGN.md) |
| **接入度与五因拆解** | 计算双向物流接入度 `LA` 并守恒拆解为 `UpstreamShortage`、`Disconnected`、`SeaAccessCap`、`LandCapacityCap`、`TransitCapacityCap` 五项原因与双语提示 | [经济设计](docs/ECONOMY_DESIGN.md) |
| **原生 `CArrow` 与三层缓存** | 复用引擎原生 `CArrowObject` 与提交上下文绘制 148 种样式/9 组调色板；路由、视图聚合、原生几何三层缓存，对象池上限 `8,192`，冷建每帧最多 `16` 条 / `2 ms` 软预算 | [架构与货流口径](docs/ARCHITECTURE.md) |
| **可选实验经济写入** | 默认双关；开启后经独立开关驱动阶段 2B 价格影响与阶段 3B 本地运力买单（`< 2%` 销售额上限），写入前复核单机标志、世界与快照版本 | [经济设计](docs/ECONOMY_DESIGN.md) |

<details>
<summary><b>查看发布包文件清单（v0.1）</b></summary>

`v0.1` 玩家包（`Victoria3-Logistics-System-v0.1-win64.zip`）交付以下文件，完整 SHA-256 核对命令见[引擎适配与构建身份](docs/ENGINE_RE_NOTES.md)：

| 文件 | 大小 / 摘要 | 作用 |
|---|---|---|
| `deploy.ps1` | PowerShell 部署脚本 | 校验运行中进程与 `version.dll` 冲突、原子部署与安全卸载回滚 |
| `dist/version.dll` | `488,784` B · `66f011d3…` | 系统 `version.dll` 代理引导，负责加载 `binaries\freight\freight.dll` 并写 `loader.log` |
| `dist/freight/freight.dll` | `9,977,679` B · `c4ed6bf6…` | 核心主体，内嵌 10 项 RCDATA 资源（箭头定义与着色器包、5 份基础地图数据、原生 GUI 片段与中英文本地化） |
| `README.md` | 安装与使用说明 | 玩家快速上手、配置与卸载指南 |
| `THIRD_PARTY_NOTICES.txt` | 第三方许可全文 | Dear ImGui、stb、ProggyClean、MinHook/HDE 与 MinGW-w64/GCC 运行时声明 |

</details>

## 开发者指南

### 文档导航

| 文档 | 内容说明 |
|---|---|
| [当前状态与优先级](docs/STATUS.md) | 当前开发主线、1–5 号优先问题与阶段验收门槛 |
| [常见问题与排查](docs/TROUBLESHOOTING.md) | `version.dll` 冲突、页签缺失、隐藏线路、只读恢复与可编辑资源排查 |
| [实测结果与已知限制](docs/RESULTS.md) | `v0.1` 玩家包实机检查、R300 容量反例、经济停写残差与 A25 性能实测 |
| [验收规程](docs/BENCHMARKING.md) | A01–A27 检查表、隔离实机测试规范、A25 QPC 计时与经济试验方法 |
| [架构与货流口径](docs/ARCHITECTURE.md) | 模块数据流、国际/国内数量口径、线宽与图例规则、线程与三层缓存边界 |
| [经济设计](docs/ECONOMY_DESIGN.md) | 原版 `1.15` 参数参考、州容量与 P1/P2 优先级、LA 公式、方案 3B 护栏、第二版规划 |
| [引擎适配与构建身份](docs/ENGINE_RE_NOTES.md) | `1.15.3` / `1.15.1` 交付哈希、能力边界、GUI 变量桥接、CArrow 生命周期与迁移流程 |
| [总计划](docs/MASTER_PLAN.md) | 产品目标、文档裁决顺序、已确认取舍、§2.4 原始资料按主题重读表与 P0–P7 门槛 |
| [贡献指南](docs/CONTRIBUTING.md) | 预检与共享 claim、仓库外备份、工具链、离线/完整回归命令、`tools/` 分类与发布检查 |
| [更新记录](docs/CHANGELOG.md) | 按里程碑与轮次（R 编号）记录的玩家与开发者变更及历史基线索引 |
| [原始 Starter 归档说明](docs/archive/README.md) | `docs/archive/starter/` 冻结需求原文与 SHA-256 清单说明 |

### 项目目录

- [native/](native/)：C++20 核心运行时（`native/src/`）、离线单测与只读探针（`native/test/`）、GUI 与着色器源资源（`native/assets/`）、第三方库（`native/third_party/`），以及构建与测试脚本（[build.ps1](native/build.ps1)、[build_tests.ps1](native/build_tests.ps1)）。
- [data/](data/)：参与打包嵌入的 5 份基础地图数据文件（`heights.bin`、`positions.txt`、`provinces.bin`、`splines.bin`、`terrain_names.txt`）。
- [tools/](tools/)：资源打包、静态身份核验、文档校验（[check_docs.py](tools/check_docs.py)）、着色器/GUI/部署/ABI 测试与开发分析工具，玩家运行时不调用。
- [docs/](docs/)：中文工程文档、验收记录与冻结归档；根目录 [deploy.ps1](deploy.ps1) 负责部署与卸载。`dist/` 与 `native/build/` 为 Git 忽略的本地产物，私人存档与原始证据留在仓库外。

<details>
<summary><b>展开源码构建、离线回归、Victoria 3 1.15.3 RVA 清单与致谢</b></summary>

### 源码构建与离线回归

需要 Windows x64、PowerShell、MSYS2 UCRT64（`g++` C++20、`windres`）及 Python 3.12。首次运行前请安装开发依赖，并按[贡献指南](docs/CONTRIBUTING.md)核对本机工具链路径：

```powershell
python -m pip install -r requirements.txt Pillow
# 离线试编、离线回归与文档一致性检查（游戏运行期间也可安全执行）
powershell -ExecutionPolicy Bypass -File native\build.ps1 -Offline
powershell -ExecutionPolicy Bypass -File native\build_tests.ps1 -Offline
python -B tools\check_docs.py
```

正式构建与完整回归前请**关闭所有 Victoria 3 进程**，再按顺序执行：

```powershell
powershell -ExecutionPolicy Bypass -File native\build.ps1
powershell -ExecutionPolicy Bypass -File native\build_tests.ps1
python -B tools\verify_embedded.py
powershell -ExecutionPolicy Bypass -File tools\selftest.ps1
powershell -ExecutionPolicy Bypass -File tools\test_debug_default.ps1
```

### 引擎 RVA 证据（Victoria 3 `1.15.3`）

- **目标文件**：Steam Windows x64 `victoria3.exe`（`100,431,480` 字节）
- **SHA-256**：`e7fe351a1428a6fc402c3c3369e682671a3483c76cebc1969df50c84e8056a25`
- **默认加载基址**：`0x140000000`（所有地址均为相对虚拟地址 RVA，启动时校验精确 SHA-256 + `25` 处入口签名 + `6` 处原版排序签名，不可跨游戏版本直接沿用；旧版 `-Profile 1.15.1` 维护独立偏移表，对应 `fb4ec069…`）

| 子系统 | 关键 1.15.3 RVA | 作用与源码出处 |
|---|---|---|
| **原生 `CArrow` 与渲染 Pass** | `0x03AF0190`、`0x02995F70`、`0x03AF0270`、`0x03AEF990`、`0x03AF0910`、`0x0298F790`、`0x03ADA8B0`、`0x03AF12E0`、`0x03AF0520`、`0x05439DC0`、`0x0544BEB0`、`0x05447A90`、`0x05C71210`、`0x0544E658`、`0x04AF8498`、`0x04929670` | 箭头构造、路径偏移、顶点与常量缓冲、类型查找、Pass 提交与分配器（`offsets.h`、`arrow_lease.h`） |
| **VFS 与原版 GUI 桥接** | `0x03E39160`、`0x03E3E5A0`、`0x03E25E30`、`0x03E3D950`、`0x03D89650`、`0x00848C90`、`0x0067F440`；原版排序 6 处：`0x01A03F30`、`0x01A041C0`、`0x01A07890`、`0x01A11A50`、`0x0203FC50`、`0x0203E8D0` | 冻结前资源挂载、GUI 变量桥接、字符串表与市场/州原生排序（`offsets.h`、`native_logistics_sort.cpp`） |
| **快照窗口、世界与国际贸易** | `0x036AF950`、`0x01098026`、`0x014C5860`、`0x00CB3DD0`、`0x00D1B040`、`0x00DBCE00`、`0x00D11C30`、`0x00F3E090`、`0x00B189D0` | 命令完成读取窗口、世界析构、4 参国际选路、世界市场枢纽与海峡费用查询（`offsets.h`） |
| **只读数据库与面板注册表** | `0x05461BF8`、`0x047AEE20`、`0x047AD8D8`、`0x05C70D28`、`0x05CACA08`、`0x05C3FA90`、`0x0489CE80`、`0x048B30F8`、`0x048533A8`、`0x04853F80`、`0x0470D468` | 商品库槽位、界面处理器、市场/州面板与数据对象虚表核验（`offsets.h`、`state_market.h`） |
| **可选实验经济（默认关闭）** | `0x00DACDD0`、`0x00DAD050`、`0x0148ACC0`；联机守卫 `0x05C9D6D0` | 阶段 2B 价格影响更新、阶段 3B 本地买单重建、商品计数累加与联机拒写守卫（`offsets.h`、`native_economy_write.h`） |

### 致谢与第三方组件

- 诊断界面库：[Dear ImGui 1.91.5](https://github.com/ocornut/imgui/tree/v1.91.5)（MIT，含 stb 库与 ProggyClean 字体）。
- 运行时钩子库：[MinHook](https://github.com/TsudaKageyu/minhook) 与 Hacker Disassembler Engine（BSD-2-Clause）。
- Windows 工具链运行时：MinGW-w64、Winpthreads 与 GCC Runtime Libraries（含 GCC Runtime Library Exception 3.1）。

</details>

## 许可协议与第三方声明

本项目源码**尚未选定许可证**。在确定项目许可证之前，请勿假设额外授权范围。第三方组件许可全文见 [THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt)，派生数据、界面与着色器的发布核查要求见[贡献指南 · 发布检查](docs/CONTRIBUTING.md#发布检查)。
