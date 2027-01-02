<div align="center">

# Victoria 3 Logistics System

**简体中文** | [English](README.en.md)

**《维多利亚 3》`1.15.3` 原生面板物流可视化与物流经济扩展（Windows x64）**<br>
*Native-UI freight visualization, map flow arrows, and logistics economy system for Victoria 3 `1.15.3`*

[![Release](https://img.shields.io/github/v/release/NoFires/victoria3-logistics-system?label=Release&color=blue)](https://github.com/NoFires/victoria3-logistics-system/releases/latest)
[![Build](https://img.shields.io/github/actions/workflow/status/NoFires/victoria3-logistics-system/release.yml?branch=main&label=Win64%20CI)](https://github.com/NoFires/victoria3-logistics-system/actions/workflows/release.yml)
[![Game](https://img.shields.io/badge/Victoria%203-1.15.3%20Steam%20Win64-informational)](#安装与卸载)
[![License](https://img.shields.io/badge/License-MITNC--1.1-orange)](LICENSE)

[下载最新玩家包](https://github.com/NoFires/victoria3-logistics-system/releases/latest) · [在游戏里看什么](#在游戏里看什么) · [安装与卸载](#安装与卸载) · [与 V3 Performance 共存](#与-v3-performance-共存链式转发) · [物流经济与兼容性](#物流经济与兼容性) · [报错排查与日志反馈](#报错排查与日志反馈) · [核心机制](#核心机制与发布包) · [更新记录](docs/CHANGELOG.md) · [开发者指南](#开发者指南)

</div>

---

Victoria 3 Logistics System 在《维多利亚 3》的原版市场与州面板里接入「物流」视图，通过游戏原生 `CArrow` 渲染货流路线，并将实算的物流接入度与铁路运力需求接入单机经济（价格影响与本地运力买单默认开启，可在 `freight.ini` 关闭切回纯只读）。国际贸易沿用游戏记录与原版选路，国内货流由模型按同市场州供需与当前可用连接分配。**运行游戏无需 Python、外部启动器 Mod 或播放集条目。**

**首次安装请先看[安装与卸载](#安装与卸载)**。关闭游戏和启动器，先检查 `binaries\` 中是否已有其他项目的 `version.dll`，切勿直接覆盖。

> [!NOTE]
> **单机模式默认开启物流经济（`economy_beta=1`、`economy_settle=1`），联机或单机身份不明时自动拒写。** 价格影响与本地运力结算会改变州内价格和运力需求；停写恢复已于主干 R305 改进（48 日双开停写后次日恢复 `265/272` 州、12.25 日后仍余 `6` 州缓存差异；旧 R299 未含该修复时停写 50 日后仍有 `100` 州差异），**跨年停写对照与十年实机验收尚未完成**，游玩前建议备份重要存档；若仅需纯只读可视化，可在 `freight.ini` 中将两项设为 `0`。

## 在游戏里看什么

| 想知道什么 | 在哪里看 | 怎么解读 |
|---|---|---|
| 煤炭从哪里进来 | 州 → 本地价格 → 点击煤炭行的「物流」→ 输入 | 绿色为输入，橙色为输出。切换海路和陆路可分段查看同一条路线。 |
| 哪些路最繁忙 | 市场 → 物流 → 热度 | 按全市场最大区段货量分五档（`20% / 40% / 60% / 80%`），红色表示相对全市场货量较大；判断是否拥堵还要看接入度。 |
| 一类商品占了多少运输量 | 市场 → 物流 → 搜索或分类 | 贸易量卡跟随筛选，商品占比始终以全市场为分母。悬停只临时改变地图显示。 |
| 缺货时该查哪一环 | 悬停市场或州的「物流接入度」 | 分开列出供需缺口、断路、海运上限、收发端容量和过境容量五项原因。扩建铁路前先比较收发两端的剩余运力。 |

- **线宽与图例**：线宽按正的区段商品数量分八档（阈值 `10 / 50 / 200 / 500 / 2,000 / 5,000 / 20,000`，相对宽度 `0.5` 到 `6`），零数量与未满足需求不加宽。单商品模式采用稳定商品配色，净流向决定箭头（双向等量时不画单向标记）。
- **几何与单位**：缺失可核实岸端时只绘制能确定方向的片段，不补造直线，同时保留已知货量。`MU` 为已铺铁路的地图长度单位（不含未建铁路样条），`--` 表示数据尚不可用。详见[架构与货流口径](docs/ARCHITECTURE.md)。

### 实测范围与已知限制（公开版 `v0.1.1` · 主干 R315 / V3MF v2）

下表汇总归档版本 **`v0.1`（R301）** 在 Steam Windows x64 `1.15.3` 上的实际验证范围与尚未通过或未覆盖的限制。当前已发布版本为 **`v0.1.1`**（含 `proxy.cpp` 64 位截断修复与默认开启单机经济）；未发布主干 **R305–R315** 新增停写恢复改进、按游戏周调度、独立国内报价（只读试算）、影子闭环、**V3MF v2 插件迁移与深度适配**（对齐 `v0.6.0` / PR #39 / PR #40：默认 `v3mf_gfx_host=auto` 共享 `v3mf.gfx.v1`、`preferV3mfMapOverlayService = false` 保持本地 8,192 槽 `CArrow`、可选 `v3mf.panel.v1` 只读诊断面板与 `v3mf.memory.v1` 诊断）以及[经济 v2 路线图](docs/ECONOMY_ROADMAP_V2.md)与[仓储系统设计](docs/WAREHOUSE_DESIGN.md)的离线 C++20 原型，尚待统一重绑 A01–A27 实机验收，详见[实测结果](docs/RESULTS.md)与[当前优先级](docs/STATUS.md)。

| 场景 | 已验证范围 | 已知限制与待补验项 |
|---|---|---|
| **原版 `1.15.3` 市场与州面板**<br>1836 年大不列颠存档副本，默认只读 | 采集 `1,156` 州、`54` 种商品；市场提交 `210` 条线路；搜索「谷物」并清空为 `210 → 41 → 210`（复用 `0` 新增上传）；东盎格利亚州视图 `172` 条，独立桌面 GPU 读回确认面板与箭头可见 | 仅覆盖单个存档的短程运行；更多第三方界面覆盖组合未验 |
| **同档重载与短程模拟**<br>连续推进 48 个游戏小时 | 重载同一存档后世界 `1 → 2` 重新采集并提交 `210` 条；模拟 48 小时后快照更新至版本 4，正常退出（退出码 `0`）；9 项受保护输入哈希不变 | 跨档切换、真实 DXGI 设备丢失与恢复（A24）尚未实机验证 |
| **容量分配与离线回归**<br>R301 离线套件与沙箱测试 | `779` 项容量断言 + `36,000` 个随机网络（`341,534` 条流，种子 `2026123001`）通过；中英文提示、过期计划丢弃、嵌入资源与部署冲突/升级/回滚沙箱回归通过 | R301 消除 `18 → 0` 条有余量却未满足线路，但离线首次计算中位耗时上升 `+12.8%`（`316.70 → 357.10 ms`）；任意复杂环网的全局最优性未证明 |
| **GORA UI+ `1.4.9` 与海路片段** | `v0.1` 通过目录挂载 `1.4.9` 精确模板回归；缺失岸端时仅画可定向片段、不补造伪直线 | 完整四模实机运行停留在较早 R299 主体（`e76df7cc…`）；部分航线缺岸端问题（A12）待继续定位 |
| **性能（A25）与经济写入**<br>R299 同口径实机观测 | R299 三对 65 秒以上对比中，模拟速度降幅 `< 0.04%`（低于 `5%` 阈值）；3B 额外运力买单峰值占州销售额 `1.5182%`（`< 2%`、超卖 `0`） | **A25 未通过**（地图阶段 P95 增量 `+3.72` 至 `+7.86 ms`，超出 `<= 2 ms` 目标，且缺少有效前台 Present 样本）；关闭经济写入 50 日后仍有 `100` 州存在价格缓存残差；十年实机经济验收未运行 |

[完整实测记录](docs/RESULTS.md) · [验收规程 A01–A27](docs/BENCHMARKING.md) · [当前开发优先级](docs/STATUS.md)

## 设计原则

- **原版界面优先，无需启动器 Mod**。在游戏 VFS 冻结前挂载本地派生界面与资源，复用原版搜索、分类、排序、右键与商品详情。ImGui 调试面板默认关闭，正常游玩无需打开。
- **筛选不改底层数据，经济开关可独立控制**。搜索、分类、排序、悬停、隐藏线路只改变当前视图，不会反写分配结果或切换经济开关；单机默认开启价格影响与本地运力买单，也可在 `freight.ini` 随时关闭切回纯只读。
- **国际原版与国内模型分账**。国际贸易沿用原版逐州出口记录与原版所选航线，国内货流明确标示为同市场模型分配；零数量、未知数量与缺几何分开表达，不伪造直线。
- **严格版本校验与单机写入守卫**。仅在运行时加载，不改写游戏原文件；启动时校验 `victoria3.exe` 精确 SHA-256 与入口字节签名，不匹配自动停用挂钩；多人联机或无法确认单机状态时一律拒绝经济写入。

## 安装与卸载

适用于 **Steam 版《维多利亚 3》`1.15.3`（Windows x64）**。操作前请退出所有 Victoria 3 进程和 Paradox 启动器。

> [!IMPORTANT]
> **先检查 `binaries\` 目录，切勿直接覆盖已有的第三方 `version.dll`。** 如果目录中已有 V3 Performance 或其他同名引导，请保留原件并先看下方共存说明。如果此前启用过早期的 `ironroad_arrow` 启动器 Mod，请自行在启动器中停用。

### 安装前检查与选哪一种

打开游戏根目录下的 `binaries\`（在 Steam 库右键游戏 →「管理 → 浏览本地文件」），核对现有状态：

| 当前 `binaries\` 状态 | 处理方式 | 说明 |
|---|---|---|
| 首次安装，目录中没有 `version.dll` | 按下方[安装步骤](#安装步骤)一键解压复制 | 放入 `version.dll` 与 `freight\` 文件夹即可，无需脚本 |
| 已安装旧版 Freight | 先移走旧 `version.dll` 与 `freight\freight.dll`，再解压放入新版 | 自动保留 `freight.ini`、日志与用户编辑资源 |
| 已有 **V3 Performance（内置 V3MF v2 宿主）** | 使用 V3MF v2 插件包直接放入 `plugins/v3_freight/` | 见下方[V3ModFramework (V3MF v2) 插件安装](#v3modframework-v3mf-v2-插件安装)，无需 `version.dll` |
| 已有旧版 **V3 Performance**（无 V3MF v2） | 通过 V3 Performance 链式转发串联 | 见下方[与 V3 Performance 共存（链式转发）](#与-v3-performance-共存链式转发)，请勿直接覆盖 |
| 已有其他第三方 `version.dll` | **不要覆盖，先查明来源并备份** | 查阅[冲突及备份指南](docs/TROUBLESHOOTING.md#已有其他-versiondll) |

### 安装步骤

发布页直接提供预编译好的 Windows x64 玩家包，**解压复制即可使用，无需编译、无需 Python、无需脚本或启动器 Mod**：

1. 打开[最新发布页](https://github.com/NoFires/victoria3-logistics-system/releases/latest)，在 **Assets** 下下载以 `Victoria3-Logistics-System-` 开头的预编译 ZIP 和同一版本的 `SHA256SUMS.txt`（跳过两个 `Source code` 源码包）。可按[引擎适配](docs/ENGINE_RE_NOTES.md)或 `Get-FileHash` 核对 SHA-256。
2. 关闭所有 `victoria3.exe` 进程和 Paradox 启动器。停用旧版 `ironroad_arrow` 启动器 Mod（如有）。
3. 先将 ZIP 解压到游戏目录外，把包里的 **`version.dll`** 和整个 **`freight\`** 文件夹直接复制到 `<Victoria 3>\binaries\`（如果系统提示替换已有的 `version.dll`，请取消操作并检查原文件来源）。
   - *注：早期归档包 `v0.1` 将两份 DLL 放在压缩包的 `dist\` 目录内并附带 `deploy.ps1`；使用 `v0.1` 时既可直接复制 `dist\version.dll` 和 `dist\freight\` 到 `binaries\`，也可按旧说明运行 `deploy.ps1 -GameRoot $game`。后续 CI 发布的标准包均把 `version.dll` 与 `freight\` 直接放在压缩包根目录。*
4. 对照下面的目录结构（`victoria3.exe` 为游戏原有文件；标准包共 4 个文件，首次运行后会在 `binaries\freight\` 自动生成日志、配置和缓存）：

```text
Victoria 3\binaries\
├── victoria3.exe
├── version.dll                    # Freight 引导（转发系统 version.dll 导出）
└── freight\
    ├── freight.dll                # Freight 主体（内嵌 GUI、着色器与基础地图数据）
    ├── LICENSE                    # 项目许可协议（MITNC-1.1）
    ├── THIRD_PARTY_NOTICES.txt    # 第三方许可声明
    ├── loader.log                 # 引导加载日志（运行时生成）
    ├── freight.log                # 主体运行日志（超过 8 MiB 轮转为 freight.old.log）
    ├── freight.ini                # 可选配置（首次保存或手动创建前不存在，默认开启经济写入）
    ├── EDITING_RESOURCES.txt      # 可编辑资源说明（运行时自动生成）
    ├── assets\                    # 可编辑箭头与着色器（含 .defaults 默认备份）
    ├── native-gui\                # 本地派生的原版 GUI 与中英文本地化（含 .defaults）
    └── data\ & *.zip              # 自动释放的只读数据与内容寻址 VFS 缓存包
```

### 与 V3 Performance 共存（链式转发）

[V3 Performance](https://github.com/NoFires/victoria3-performance-improvement) 与本项目默认都占用 `binaries\version.dll`。如需同时启用两者，直接使用 **V3 Performance（`v0.5.3` 及以上标准玩家包）内置的链式转发** 加载 Freight（Freight 引导会按自身所在目录解析 `freight\freight.dll`，改名后仍可定位主体，全程只需改名复制，无需安装脚本）。

操作前请先关闭游戏与启动器，并在游戏目录外备份 `binaries\` 原有文件与存档：

1. **已安装 V3 Performance（最简步骤）**
   - 将本项目的玩家 ZIP 解压到游戏目录外。
   - 把解压出的 Freight `version.dll`（旧 `v0.1` 包位于 `dist\version.dll`）改名为 **`version_orig.dll`**（若 `version_orig.dll` 已被其他组件占用，可另起安全 `.dll` 文件名如 `freight_version.dll`，并在 `binaries\V3Performance\chain_dll.txt` 写这一行文件名）。
   - 将改名后的 **`version_orig.dll`** 和整个 **`freight\`** 文件夹复制到 `<Victoria 3>\binaries\`，保留 V3 Performance 原有的 `version.dll` 和 `V3Performance\` 不动。
2. **尚未安装 V3 Performance（先装了 Freight）**
   - 将 `binaries\` 中原有的 Freight `version.dll` 改名为 **`binaries\version_orig.dll`**。
   - 再把 V3 Performance 标准发布包里的 `version.dll` 与 `V3Performance\` 复制到 `binaries\`（从 V3 Performance 源码部署也可直接跑 `./deploy.ps1 -GameDir "<Victoria 3>\binaries" -ChainName version_orig.dll`）。
3. **合并后的 `binaries\` 目录结构**

```text
Victoria 3\binaries\
├── victoria3.exe
├── version.dll                    # V3 Performance 引导（负责链式转发）
├── version_orig.dll               # Freight 引导（由本包的 version.dll 改名而来）
├── V3Performance\
│   ├── Play.exe                   # 由此启动以同时启用 V3 Performance 与 Freight
│   ├── V3Performance.dll          # 其余 V3 Performance 模块及 v3perf_error.log
│   └── ...
└── freight\
    ├── freight.dll                # Freight 主体
    ├── LICENSE                    # 项目许可协议（MITNC-1.1）
    ├── THIRD_PARTY_NOTICES.txt    # 第三方许可声明
    ├── loader.log                 # Freight 引导日志
    └── freight.log                # Freight 主体日志
```

4. **启动与双日志核对**
   - 双击 **`binaries\V3Performance\Play.exe`** 启动游戏（两者同时生效；若不走 `Play.exe` 直接从 Steam 启动，V3 Performance 引导仍会转发 `version_orig.dll`，此时仅 Freight 加载）。
   - 核对 `binaries\V3Performance\v3perf_error.log`：同一次启动中应看到 `stage=runtime reason=session_active`，以及相同 `pid` 的 **`stage=version_chain reason=chain_ready`**（`partner_exports=17`）。
   - 核对 `binaries\freight\loader.log`（出现 `loaded freight.dll (error=0)`）与 `binaries\freight\freight.log`（出现 `native GUI archive mounted`），并在游戏内确认市场「物流」页签正常显示。
5. **链式共存下的卸载与升级**
   - 仅移除 Freight 时，直接删除 `binaries\version_orig.dll`（及自建的 `chain_dll.txt`）与 `binaries\freight\freight.dll`（勿仅跑 `deploy.ps1 -Uninstall`，以免遗留 `version_orig.dll` 导致每次启动报 `error=126`）。
   - 若先按 V3 Performance 文档卸载性能补丁并将 `version_orig.dll` 改回 `version.dll`，Freight 即恢复独立运行。

> [!WARNING]
> **共存前置条件与当前限制**：
> - **仅搭配 V3 Performance 标准玩家版**：Freight 与 V3 Performance 的 **`-TaskTiming` 性能剖析构建严格不兼容**（双方在 `0x036AF950` / `0x00CB3DD0` 存在重叠入口挂钩）。
> - 主干 R305–R311 已与 V3 Performance `0.5.4` 完成[短程单机默认双开、切速与只读对照](docs/RESULTS.md#r305-经济修复与联合验证)；R312 进一步支持读取 `V3Performance\chain_dll.txt` 自定义链名。默认链会推迟 9 秒初始化图形界面，其他启动速度和长期经济效果待验证。仅需只读时，在 `freight.ini` 中设置 `economy_beta=0`、`economy_settle=0`。
> - **版本与验收提示**：`proxy.cpp` 的 `GetFileVersionInfoByHandle` 64 位参数截断缺陷已在 `v0.1.1` 及之后版本修复并通过隔离加载器回归（含 `version_orig.dll` 改名加载测试），早期 `v0.1` 归档包仍含该缺陷，串联共存请使用 `v0.1.1`+；**当前已发布包（`v0.1.1`）尚未包含 R305–R315 及 V3MF v2 插件迁移改动**。未发布主干已完成 V3MF v2 两阶段启动、双后端服务适配（对接已合入的 `v0.6.0` / PR #39 / PR #40：插件模式默认 `v3mf_gfx_host=auto` 优先 `v3mf.gfx.v1` 与 `v3mf-overlay` 零冲突共存，`v3mf_gfx_host=off` 可强制回退本地 DXGI；`preferV3mfMapOverlayService` 仍锁死 `false` 保留本地 8,192 槽 `CArrow`；新增可选 `v3mf.panel.v1` 只读面板与 `v3mf.memory.v1` 诊断）、PE 能力门控与双包 CI（同时完整保留独立过渡版），实机插件联验与 A01–A27 统一重绑尚未完成。试用前请备份 `binaries\` 与存档。详见[已有其他 version.dll](docs/TROUBLESHOOTING.md#已有其他-versiondll)。

### V3ModFramework (V3MF v2) 插件安装

若已安装支持 **V3ModFramework (V3MF v2)** 的 V3 Performance（或后续独立 MOD 框架），推荐使用插件包，无需占用 `binaries\version.dll`（独立过渡版 `version.dll + freight/` 仍同步保留）：

1. **下载与核对**：在发版页下载 `Victoria3-Logistics-System-<tag>-v3mf-plugin-win64-v3-1.15.3.zip` 与配套 **`SHA256SUMS-plugin.txt`**（与独立包的 `SHA256SUMS.txt` 独立，互不覆盖）。
2. **解压与放置**：关闭游戏和启动器，将压缩包解压到游戏目录外，将 `V3Performance\plugins\v3_freight\` 复制到 `<Victoria 3>\binaries\V3Performance\plugins\v3_freight\`（包含 `v3_freight.dll`、`plugin.json`、`LICENSE`、`THIRD_PARTY_NOTICES.txt` 共 4 个文件；源码部署可运行 `powershell -ExecutionPolicy Bypass -File .\deploy.ps1 -Plugin -GameRoot $game`）。下一期框架目录更名为 `V3ModFramework` 时，构建/部署/打包仅需传 `-FrameworkDirName V3ModFramework` / `--framework-dir V3ModFramework`，无需修改源码。
3. **首次授权与旧数据迁移**：首次加载前在 V3MF 管理器中审核并授予插件声明的能力 `hook,gfx,config,content,gui`（`gui` 仅用于可选 `v3mf.panel.v1` 只读诊断面板，由可选依赖 `v3mf-overlay` 提供且 0 引擎 Hook；拒授 `gui` 不阻断插件加载并静默降级）。插件保留原版市场/州物流面板（含 GORA 1.4.9）与 `Insert` 调试 UI，优先接入 `v3mf.vfs.v1`/`v3mf.config.v1`/`v3mf.gfx.v1`（`v3mf_gfx_host=auto`，可设 `off` 回退本地 DXGI）、`v3mf.memory.v1`/`v3mf.gui_vars.v1`/`v3mf.panel.v1` 与 `v3perf.{session,gui,game}.v1`（`v3mf.map_overlay.v1` 因上游暂无生产 `CArrowObject` 后端仍保持 `false`，使用本地受保护 8,192 槽 `CArrow`；其余服务缺失时自动降级，控制台可用只读命令 `freight [status | panel [show|hide|toggle|status]]`）；可编辑资源、日志、`freight.ini` 与 `state\` 均收敛在插件目录，首次启动只读无损迁移旧 `binaries\freight\` 中用户改过的文件（写 `.legacy_migrated`，不改动旧目录），并经 `.v3mf_config_seeded` 无损播种设置项而不覆盖老玩家已关闭的经济开关。
4. **当前实测边界**：公开发布包仍为 `v0.1.1`（尚未含插件包）；V3MF v2 插件包随后续 CI 标签发布，两阶段启动实机耗时、`MountData`/VFS 时序、与 `v3mf-overlay` 同屏共存及 A01–A27 联验尚未完成，第二版成交价仍冻结。

### 启动与验证

1. 像平时一样通过 Steam 或 Paradox 启动器启动《维多利亚 3》（无需额外启动器或启动参数；与 V3 Performance 共存时改用 `binaries\V3Performance\Play.exe`）。
2. 进入存档后打开**市场**面板，确认出现 **「物流」**（英文界面为 **Logistics**）页签；打开任意州面板的「本地价格」，确认商品行出现物流入口。
3. 如需核对加载状态：
   - 打开 `binaries\freight\loader.log`，确认末尾出现 `loaded freight.dll (error=0)`。
   - 打开 `binaries\freight\freight.log`，按本次启动时间戳确认包含 `native GUI archive mounted` 以及 `economy settings`（默认 `beta=1.000`、`settle=1`；旧 `v0.1` 归档包默认为 `0`）。
   - `Insert` 键用于切换可选的 ImGui 诊断面板，默认关闭，正常游玩无需打开。

### 升级与卸载

先退出游戏和 Paradox 启动器，备份所需日志或配置：

| 安装方式 | 卸载 / 升级步骤 |
|---|---|
| 一键解压安装（独立） | 移走 `binaries\version.dll` 与 `binaries\freight\freight.dll`（及 `freight\LICENSE`、`freight\THIRD_PARTY_NOTICES.txt`）。升级时再放入新版即可；`freight.ini`、日志与用户编辑资源会保留在 `binaries\freight\` 中。 |
| 链式共存（搭配 V3 Performance） | 移走 `binaries\version_orig.dll`（及自建的 `V3Performance\chain_dll.txt`）与 `binaries\freight\freight.dll`。保留 V3 Performance 自身文件不动。 |
| V3MF v2 插件模式 | 移走 `binaries\<FrameworkDir>\plugins\v3_freight\` 中的 4 个发行文件（`v3_freight.dll`、`plugin.json`、`LICENSE`、`THIRD_PARTY_NOTICES.txt`），或运行 `powershell -ExecutionPolicy Bypass -File .\deploy.ps1 -Plugin -GameRoot $game -Uninstall`（支持 `-FrameworkDirName V3ModFramework`）。用户配置、可编辑资源、`.legacy_migrated`、`.v3mf_config_seeded`、`state\` 与日志会被保留，且不触碰宿主 `version.dll` 与其他插件。 |
| 源码 / 旧版 `deploy.ps1` 部署 | 运行 `powershell -ExecutionPolicy Bypass -File .\deploy.ps1 -GameRoot $game -Uninstall`，脚本会移除两份 DLL 并在存在旧 `version.dll.ironroad-backup` 时自动还原。 |

如需彻底清理，在卸载并备份所需配置和日志后手动移走 `binaries\freight\` 即可。

## 物流经济与兼容性

单机模式下，价格影响与本地运力结算**默认开启**（`economy_beta=1`、`economy_settle=1`）。首次运行未保存配置时不存在 `binaries\freight\freight.ini`，主体直接按开启默认值运行。如需微调参数或切回纯只读可视化，请先退出游戏，再以 **UTF-8 无 BOM**、无空格的 `key=value` 格式编辑 `binaries\freight\freight.ini`：

```ini
# 默认启用（省略文件时等同下方配置）
economy_beta=1
economy_settle=1

# 若只需纯只读物流可视化，将两项均改为 0：
# economy_beta=0
# economy_settle=0
```

### freight.ini 配置项

`freight.ini` 中的六个物流经济键由 [native_economy_write.h](native/src/native_economy_write.h) 解析（R312 主干自动剥离首行 UTF-8 BOM、裁剪键值空白，非法 `economy_beta`/`economy_settle` fail-closed 归零/关闭；为兼容已发布的 `v0.1.1`，手工编辑仍推荐无空格与 UTF-8 无 BOM）：

| 配置键 | 默认值 | 有效范围 | 作用 |
|---|---:|---|---|
| `economy_beta` | `1` | `0`–`1` | 阶段 2B 价格影响权重；`> 0` 时启用价格影响写入，`0` 关闭 |
| `economy_settle` | `1` | `1` 开启 / `0` 关闭 | 阶段 3B 本地运力（`transportation`）额外买单开关，与 `economy_beta` 独立 |
| `economy_k1` | `20` | `>= 0` | 非铁路净基础设施转免费基础运力的系数（`0` 关闭免费基础池） |
| `economy_c_trans` | `0.05` | `0.01`–`100` | 每单位铁路货流消耗的运力（`k2 = 1 / economy_c_trans`） |
| `economy_impact_min` | `0.15` | `0`–`1` | 价格影响下限因子（实际下限为 `beta × economy_impact_min`） |
| `economy_max_la_step` | `0.10` | `0.01`–`1` | 物流接入度（LA）的最大变化。`v0.1.1` 按快照限幅，R309+ 主干单机写入按游戏周限幅 |

- **切换只读或恢复默认**：游戏内按 `Insert` → `Diagnostics` → `Logistics Economy`，点击 `Read-only (off)` 可一键关闭两项经济写入并保存，点击 `Reset economy to defaults` 恢复默认开启配置；也可退出游戏后手动编辑 `freight.ini`。详见[如何切换只读与恢复默认](docs/TROUBLESHOOTING.md#如何恢复只读)与[经济设计](docs/ECONOMY_DESIGN.md)。
- **写入保护**：双关时不挂载经济写钩子；开启后，若处于多人联机或无法确认单机状态一律拒写，且方案 3B 额外买单价值严格限制在州建筑销售总值的 `2%` 以下。界面筛选、悬停与隐藏线路不会切换经济开关。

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
<summary><b>启用后会改变游戏玩法、数值或存档吗？能否切回纯只读？</b></summary>

会。单机模式下默认开启价格影响（`economy_beta=1`）与本地运力买单（`economy_settle=1`），让物流接入度影响州本地价格权重、铁路货流产生额外运力需求；但不修改磁盘上的游戏原文件，联机时也自动拒写。如果只想纯看地图货流、不改经济，可在 `freight.ini` 将两项均设为 `0`（或在 `Insert` 调试面板点击 `Read-only (off)`）。注意关闭写入后已生成的价格影响缓存不会立即归零，游玩前建议保留原版存档备份，详见[停写观察](docs/RESULTS.md#经济写入与停写)。

</details>

<details>
<summary><b>如何与 V3 Performance 性能补丁一起使用？</b></summary>

两者默认都占用 `binaries\version.dll`，请通过 **V3 Performance 标准玩家版内置的链式转发**串联：将本包的 `version.dll` 改名为 `binaries\version_orig.dll`（或写入 `binaries\V3Performance\chain_dll.txt`）、放入 `binaries\freight\`，再使用 V3 Performance 的 `version.dll` 与 `Play.exe` 启动。完整步骤、双日志核对方式及前置限制（仅限标准版、不支持 `-TaskTiming` 剖析版、长期联合经济效果待验证）见[与 V3 Performance 共存（链式转发）](#与-v3-performance-共存链式转发)。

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
| **引导、V3MF v2 插件与 VFS 挂载** | 独立过渡版由 `version.dll` 转发 17 个导出加载 `freight\freight.dll`；V3MF v2 插件版通过两阶段启动（`early_init` → `V3MF_EVENT_MAIN_READY` → `V3MF_EVENT_PLUGINS_LOADED`）优先对接 `v3mf.vfs.v1` / `v3mf.config.v1` / `v3mf.gfx.v1`（默认 `v3mf_gfx_host=auto`）/ `v3mf.panel.v1`（可选只读）/ `v3mf.memory.v1` 与 `v3perf.{session,gui,game}.v1`（`v3mf.map_overlay.v1` 锁死 `false`，保持本地 8,192 槽 `CArrow`），在 VFS 冻结前挂载箭头、着色器与原版 GUI | [架构与货流口径](docs/ARCHITECTURE.md) |
| **国际贸易还原** | 读取原版逐州出口记录与原版所选航线（`1.15.3` 按交易方国家选路），保持 `1` 商品单位 = `100,000` 定点单位，不以静态图重算海路 | [架构与货流口径](docs/ARCHITECTURE.md) |
| **国内货流与容量求解** | 同市场、同商品最小费用最大流分解国内货流（陆地/铁路/海运/内河与沿岸/港内接驳分费率）；容量层按非铁路净基建与可用运力拆分收发优先（P1）与过境（P2） | [经济设计](docs/ECONOMY_DESIGN.md) |
| **接入度与五因拆解** | 计算双向物流接入度 `LA` 并守恒拆解为 `UpstreamShortage`、`Disconnected`、`SeaAccessCap`、`LandCapacityCap`、`TransitCapacityCap` 五项原因与双语提示 | [经济设计](docs/ECONOMY_DESIGN.md) |
| **原生 `CArrow` 与三层缓存** | 复用引擎原生 `CArrowObject` 与提交上下文绘制 148 种样式/9 组调色板；路由、视图聚合、原生几何三层缓存，对象池上限 `8,192`，冷建每帧最多 `16` 条 / `2 ms` 软预算 | [架构与货流口径](docs/ARCHITECTURE.md) |
| **物流经济写入与独立报价** | 单机默认开启（可在 `freight.ini` 独立关闭）；驱动阶段 2B 价格影响与阶段 3B 本地运力买单（`< 2%` 销售额上限），写入前复核单机标志、世界与快照版本；未发布主干 R311–R312 新增[只读独立报价与影子闭环](docs/ECONOMY_PROPOSAL.md)（未切换成交价） | [经济设计](docs/ECONOMY_DESIGN.md) |

<details>
<summary><b>查看发布包文件清单</b></summary>

CI 发布提供两套互补的 Windows x64 玩家包（校验单分开命名，绝不互相覆盖；早期归档 `v0.1` 的 SHA-256 核对见[引擎适配与构建身份](docs/ENGINE_RE_NOTES.md)）：

- **独立过渡包**：`Victoria3-Logistics-System-<tag>-win64-v3-1.15.3.zip` + `SHA256SUMS.txt`（解压复制到 `binaries\`，共 4 文件）：

| 文件 | 参考体积 / `v0.1` 摘要 | 作用 |
|---|---|---|
| `version.dll` | `488,784` B · `66f011d3…` | 系统 `version.dll` 代理引导，负责定位并加载同目录 `freight\freight.dll` 并写 `loader.log` |
| `freight/freight.dll` | `9,977,679` B · `c4ed6bf6…` | 核心主体，内嵌 10 项 RCDATA 资源（箭头定义与着色器包、5 份基础地图数据、原生 GUI 片段与中英文本地化） |
| `freight/LICENSE` | MITNC-1.1 全文 | 项目源码与发行许可协议 |
| `freight/THIRD_PARTY_NOTICES.txt` | 第三方许可全文 | Dear ImGui、stb、ProggyClean、MinHook/HDE、V3MF 头文件（`native/third_party/v3mf/`）与 MinGW-w64/GCC 运行时声明 |

- **V3MF v2 插件包**（随后续标签发布）：`Victoria3-Logistics-System-<tag>-v3mf-plugin-win64-v3-1.15.3.zip` + `SHA256SUMS-plugin.txt`（解压复制到 `binaries\`，不含 `version.dll`，共 4 文件）：
  - `V3Performance/plugins/v3_freight/v3_freight.dll`（动态加载图形系统库、通过 `v0.6.0` `gfx` 双清单能力门控与 10 项 RCDATA 校验）
  - `V3Performance/plugins/v3_freight/plugin.json`（`min_api_version: 2`、`early_init: true`、`require_build: true`、`capabilities: ["hook","gfx","config","content","gui"]`、`optional_dependencies` 含 `"v3mf-overlay"`）
  - `V3Performance/plugins/v3_freight/LICENSE` 与 `THIRD_PARTY_NOTICES.txt`

*(源码部署可使用仓库根目录的 [deploy.ps1](deploy.ps1)，独立版默认，插件版加 `-Plugin [-FrameworkDirName V3Performance|V3ModFramework]`。)*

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
| [经济设计](docs/ECONOMY_DESIGN.md) | 原版 `1.15` 参数参考、州容量与 P1/P2 优先级、LA 公式、方案 3B 护栏、第一版边界 |
| [经济系统深度完善路线图 (v2+)](docs/ECONOMY_ROADMAP_V2.md) | 第一版诊断、四阶段演进与 7 项 Stage 3 硬门控、BSP 连续加权水注、三层耦合与离线 C++20 原型 |
| [仓储系统可行性与架构设计](docs/WAREHOUSE_DESIGN.md) | 跨周战备缓冲模型、正交库容、反刷钱与腐损黑洞防御、多分支伴生持久化、跨模块契约与离线引擎原型 |
| [引擎适配与构建身份](docs/ENGINE_RE_NOTES.md) | `1.15.3` / `1.15.1` 交付哈希、能力边界、GUI 变量桥接、CArrow 生命周期与迁移流程 |
| [总计划](docs/MASTER_PLAN.md) | 产品目标、文档裁决顺序、已确认取舍、§2.4 原始资料按主题重读表与 P0–P7 门槛 |
| [贡献指南](docs/CONTRIBUTING.md) | 预检与共享 claim、仓库外备份、工具链、离线/完整回归命令、`tools/` 分类与发布检查 |
| [更新记录](docs/CHANGELOG.md) | 按里程碑与轮次（R 编号）记录的玩家与开发者变更及历史基线索引 |
| [原始 Starter 归档说明](docs/archive/README.md) | `docs/archive/starter/` 冻结需求原文与 SHA-256 清单说明 |

### 项目目录

- [native/](native/)：C++20 核心运行时（`native/src/`）、离线单测与只读探针（`native/test/`）、GUI 与着色器源资源（`native/assets/`）、第三方库（`native/third_party/`），以及构建与测试脚本（[build.ps1](native/build.ps1)、[build_tests.ps1](native/build_tests.ps1)）。
- [data/](data/)：参与打包嵌入的 5 份基础地图数据文件（`heights.bin`、`positions.txt`、`provinces.bin`、`splines.bin`、`terrain_names.txt`）。
- [tools/](tools/)：资源打包、静态身份核验、文档校验（[check_docs.py](tools/check_docs.py)）、着色器/GUI/部署/ABI 测试与开发分析工具，玩家运行时不调用。
- [docs/](docs/)：中文工程文档与验收记录，[docs/en/](docs/en/CONTRIBUTING.md) 提供英文指南，[docs/archive/](docs/archive/README.md) 保留冻结原始需求；根目录 [deploy.ps1](deploy.ps1) 供源码部署与卸载。`dist/`、`native/build/`、`release_out/` 与 `.local/` 为 Git 忽略的本地产物，私人存档与原始证据留在仓库外。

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

正式构建、完整回归与一键解压包打包前请**关闭所有 Victoria 3 进程**，再按顺序执行（`native\build.ps1` 支持 `-Toolchain` 或 `V3_TOOLCHAIN`）：

```powershell
powershell -ExecutionPolicy Bypass -File native\build.ps1
powershell -ExecutionPolicy Bypass -File native\build_tests.ps1
python -B tools\verify_embedded.py
python -B tools\package_release.py --tag v0.1.1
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
| **物流经济写入（单机默认开启）** | `0x00DACDD0`、`0x00DAD050`、`0x0148ACC0`；联机守卫 `0x05C9D6D0` | 阶段 2B 价格影响更新、阶段 3B 本地买单重建、商品计数累加与联机拒写守卫（`offsets.h`、`native_economy_write.h`） |

### 致谢与第三方组件

- 诊断界面库：[Dear ImGui 1.91.5](https://github.com/ocornut/imgui/tree/v1.91.5)（MIT，含 stb 库与 ProggyClean 字体）。
- 运行时钩子库：[MinHook](https://github.com/TsudaKageyu/minhook) 与 Hacker Disassembler Engine（BSD-2-Clause）。
- Windows 工具链运行时：MinGW-w64、Winpthreads 与 GCC Runtime Libraries（含 GCC Runtime Library Exception 3.1）。

</details>

## 许可协议

本项目源码采用 **MIT + No Capture License（MITNC-1.1，`LicenseRef-MITNC-1.1`）**，详见 [LICENSE](LICENSE)（基于行为约束的源码可用协议，规定了「No Capture」使用条款，非 OSI 开源协议）。Dear ImGui、MinHook、V3MF 头文件（`native/third_party/v3mf/`）与 MinGW-w64/GCC 运行时等第三方组件保留各自原有许可，全文见 [THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt)；派生数据、界面与着色器的发布检查见[贡献指南 · 发布检查](docs/CONTRIBUTING.md#发布检查)。
