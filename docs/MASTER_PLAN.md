# Freight 总计划

**简体中文** | [English](en/MASTER_PLAN.md) · [首页](../README.md) · [当前优先级](STATUS.md) · [贡献指南](CONTRIBUTING.md) · [验收条件](BENCHMARKING.md) · [实测结果](RESULTS.md)

## 1. 产品目标

让玩家在原版市场、州和商品界面读懂货物从哪里来、沿哪些路流动、缺口出在哪里，并在单机模式默认启用物流接入度价格影响与本地运力买单（可在 `freight.ini` 关闭切回纯只读）。交付采用引导和主体两份 DLL。

| 范围 | 要交付的能力 | 约束 |
|---|---|---|
| 一期可视化 | 原版搜索、分类、排序、悬停、详情、显示和隐藏，地图使用原生 CArrow | 过滤只改变视图。国际沿用原版商品量与所选路线，国内明确标注模型分配。 |
| 二期《物流改写》第一版 | 双向物流接入度、州与海运容量、两项独立经济开关、缺口原因 | 当前开发主线。单机默认开启（`beta=1`、`settle=1`），可在 `freight.ini` 关闭切回只读，写入前验证单机、世界、计划和余量。 |
| 第二版 | 商品权重、实际扣费、水运收益、建设试算、跨国中转、地形与战争影响 | 见[经济设计 §8](ECONOMY_DESIGN.md)。第一版阶段 1–4 完整验收并交付前不实施。 |

## 2. 需求与原始资料

### 2.1 接管

首次完整阅读本计划、[经济设计](ECONOMY_DESIGN.md)和下方四份原文，再读 [AGENTS](../AGENTS.md)、[贡献指南](CONTRIBUTING.md)和[当前状态](STATUS.md)。按需核实[架构与数据](ARCHITECTURE.md)、[引擎适配](ENGINE_RE_NOTES.md)、[验收规程](BENCHMARKING.md)和[结果](RESULTS.md)。

### 2.2 裁决

用户最新要求优先，其次为本计划与经济设计，再次为原始资料。实现事实以当前源码、目标二进制和同构建实测为准。发现差异应记录并区分需求、当前行为和缺失的证据。旧会话的进程、授权、部署和推送状态不随文档延续。

### 2.3 已确认的取舍

- 产品采用原版面板。优先复用已验证的搜索、分类、排序、价格、右键和详情行为。ImGui 默认关闭，仅用于诊断。无需启用外部资源 Mod。
- 国际贸易遵循游戏已选线路及运河通行结果，不用静态图重算海路。国内按同市场真实可用连接分配。未知数量、已知零量和缺几何分开处理。改图按实际加载的定义、省份、铁路、港口和样条重建身份，拒绝不匹配的旧图。
- 2026-10-22 参考视频要求保留筛选 → 概览 → 商品明细的操作顺序、五档热度、分级线宽及切换商品后不残留旧线。示例数值不能用于校准。正式面板采用商品数量，距离工作量单列为模型统计，铁路长度单位为 MU。
- 国内 Freight 按原商品逐项记录目标、满足和未满足，禁止递归。第一版不注册新商品。国际贸易量、国内分配和容量模型各自保持独立，详见[数据流](ARCHITECTURE.md)。
- 自动化验收隔离用户桌面、设置和存档。允许的试验范围按本次任务确认。遇到占用继续可独立完成的离线工作。

### 2.4 按主题重读

原始 starter 包保留为历史需求。下列相对路径、原型操作和发现结果属于当时环境，现行构建步骤见[贡献指南](CONTRIBUTING.md)。

[档案说明](archive/README.md) · [00 交接说明](archive/starter/00_START_HERE.md) · [01 原始实现要求](archive/starter/01_IMPLEMENTATION_PROMPT.md) · [02 原生发现](archive/starter/02_NATIVE_DISCOVERY.md) · [03 测试与排障](archive/starter/03_TESTING_AND_TROUBLESHOOTING.md) · [原包文本清单](archive/starter/PACKAGE_MANIFEST.txt)

开始新主题或 P 阶段、恢复上下文、原文或需求变化、发现 ABI 或生命周期假设错误时，按表再次完整阅读对应文件。跨主题取并集，连续小改无需重复通读。交接时写明所读范围、约束、差异与最低通过条件。

| 主题 | 原文 | 重点 |
|---|---|---|
| 接管 P0、部署 P1、交付 P7 | 00、01、02、03 | Inspect and record、What success means、Required deliverables、Test in layers、Reporting completion |
| 原版与调试界面 P5 | 01、03 | Bring up ImGui、Architecture and ownership、Language-neutral control flow、Known symptoms |
| 快照、分配 P4、线程与生命周期 | 01、02、03 | Architecture and ownership、Freight overlay behavior、What success means、未自动化部分、分层测试 |
| CArrow P2、地图与河流 P3、线宽和颜色 P6 | 01、02、03 | 构造、常量缓冲、提交上下文、Geography and route fidelity、Discovery recipes、Creating a local arrow type、Known symptoms |
| 三层缓存、调度、性能 P3 | 01、03，涉及地图加 02 | Performance requirements 全节、所有权与控制流、Offline helper tests、Performance measurement、Known symptoms |
| 交接规范 | 00、01、03 | Validation of this handoff、Inspect and record、Required deliverables、Reporting completion |

## 3. 一期验收顺序

以下是依赖与验收要求。每次换构建按[验收规程](BENCHMARKING.md)重新绑定结果。

| 阶段 | 最小通过条件 |
|---|---|
| P0 基线 | 身份、代码差异、已知限制和可恢复备份可追溯。 |
| P1 加载 | 导出正确、内嵌资源及早期挂载有效，未知版本安全停用，安装可回滚。 |
| P2 单条原生线 | ABI、存储和线程经验证，移开校准对象仍能独立绘制，每个目标 pass 只提交一次。 |
| P3 地理与缓存 | 选路、计距和绘制沿同一批实际样条，覆盖反向、河流、港口、接缝、改图和断路，池及分帧预算受控。 |
| P4 快照与分配 | 安全复制，身份与代数一致，供需守恒、可追溯、市场隔离，旧世界结果不会复活。 |
| P5 界面 | 关闭调试面板仍能完成全部正式操作，保留原版窗口生命周期、中英文搜索、商品导航和焦点。 |
| P6 表达 | 固定线宽、颜色、分母和铁路去重规则，筛选不改分配。 |
| P7 交付 | 同一构建满足 A01–A27、性能、内存、设备恢复、安装与回滚要求，提供版本、哈希、证据与限制。 |

## 4. 玩法评审备选

**关键物资依赖**。在州的商品行解释「已分配的 100 单煤中，80 单经过甲州」。按国内每笔货流经过的中转州去重，排除起终州。多条走廊可能重叠，各州占比不可相加。没有路径证据的部分单列未知。这个读数能帮助玩家比较工业布局与交通走廊的集中度，不能用作封锁后的断供预测。仅供讨论，未立项。
