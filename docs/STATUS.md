# 当前状态与下一步

**简体中文** | [English](en/STATUS.md) · [首页](../README.md) · [总计划](MASTER_PLAN.md) · [实测结果](RESULTS.md) · [验收规程](BENCHMARKING.md) · [更新记录](CHANGELOG.md)

**2026-12-31 · R312 · [v0.1.1](https://github.com/NoFires/victoria3-logistics-system/releases/tag/v0.1.1) · Victoria 3 1.15.3**

v0.1 归档玩家包已在原版 1.15.3 完成市场、筛选、州面板、地图、同档重载与短程模拟实测（当时 `v0.1` 默认双关），进程正常退出。主干自 R303 起默认开启单机物流经济（`economy_beta=1`、`economy_settle=1`，联机拒写）。**R312 已完成一批核心修复与 R308 只读影子闭环的代码和离线单测，但尚未完成全量链接与同构建 1.15.3 实机重验；第一版尚未完成全部验收，第二版冻结。**

[v0.1 构建](ENGINE_RE_NOTES.md)修复过境运力闲置和扩建建议误导。R312 进一步补齐经济不变量、写安全（`kRvaGameIsMultiplayer` 1.15.1 fail-closed、`std::atomic_ref`、`PriceRestoreStats`、`freight.ini` BOM/空白容错与 fail-closed）、R310 分段计时与 `SetPrecomputedFacts` 去双跑、A25 `variable_probe` Robin-Hood 哈希探测/闲置跳过 ImGui/`VRAM PERF`/筛选瞬态容忍、A24 `ResizeBuffers`/设备丢失池重建/原子状态、R308 只读影子闭环及 `<freightDir>/state/` 旁路侧车检查点（仅限独立只读影子状态、不反写第一版 `m_economyClock`、排序 `(state.id, state.market)` 与唯一市场摘要及 `firstWeek * 168` 防跨档碰撞、后台异步队列落盘零命令线程 fsync）、统一工具链发现与 CI 离线 C++ 单测。部署前核对当前安装，避免影响 V3 Performance。

## 优先顺序

| 顺序 | 问题与证据 | 下一步与通过条件 |
|---|---|---|
| 1 | R310 命令线程单次 281–391 ms（[实测](RESULTS.md#r310-采集耗时与绕行分摊)）。R312 已合入采集/计划分段计时、`SetPrecomputedFacts` 去双跑、去重 `EconomyReadWindow` 与等容量/环网优先级修复（`1,120` 断言通过），**尚缺新构建实机计时**。 | 在同一 1.15.3 目标构建上采集分段耗时，复测复杂环网和多路拥堵下的优先级、海侧上限与五因守恒。 |
| 2 | R305 关闭价格影响后恢复 265 州，跨年残差未重验。R312 已补 `PriceRestoreStats`、`kRvaGameIsMultiplayer` fail-closed 与停写 `Disable()`，**尚缺实机跨年与长期证据**。 | 用同档同日对照复核停写后跨年残差和联机拒写。3B 继续追踪十年销售占比（`<2%`）、0 超卖、铁路净利与收敛。 |
| 3 | [A25 性能](RESULTS.md#性能与缓存)未过。R312 已补 Robin-Hood 哈希探测、隐藏 ImGui 跳过绘制、`VRAM PERF` 采样、满池驱逐计入帧预算与筛选瞬态容忍，**尚缺实机复测**。 | 用同一构建补齐六个可见窗口（每窗 ≥65 秒）和无 Freight 对照，正式 Present P95 增量 ≤ 2 ms，模拟降幅 ≤ 5%。 |
| 4 | A12 缺岸端未定位；A24 代码层已补 `ResizeBuffers`/设备丢失重建与原子状态，但真实设备恢复、跨档与回主菜单**仍未实机验证**。 | 定位当前版本岸线选择依据；新档须采到新世界快照并完成提交，真实 DXGI 设备恢复须验证旧资源不复用。 |
| 5 | GORA 四模实机停留在旧构建，部分部署和改图仅隔离证据；R312 已补齐部署事务回滚与 CI 离线单测，**未统一重绑 A01–A27**。 | 用同一目标构建重验四模、改图、换装与回滚，逐项补齐 A01–A27。 |

## 最近交接

**R312** 代码与定向离线单测已完成[只读影子闭环](ECONOMY_PROPOSAL.md#在游戏里查看独立报价)（扣除 `statePairs` 保留 `1e5` 余数并标 `[mix]`/`[est]`、确定性千分单、物理重量/体积/损耗、A/75-25/动态 C 对照、`ShadowValuationSnapshot`、独立只读侧车检查点持久化：不反写 `m_economyClock`、采用州/市场摘要与 `firstWeek * 168` 防跨档碰撞、后台异步队列零命令线程 fsync）及 A24/A25/经济/工具链加固。**切换红线不变**：扣款、承运方收入与 AI 投资估价三方对齐前不切换成交价，游戏仍沿用第一版价格与 3B 运输买单。下一步：全量链接新构建并在 1.15.3 实机采集 R312 分段计时与悬停排版，与 [V3 Performance #26](https://github.com/NoFires/victoria3-performance-improvement/issues/26) 联验投资估价、验证工坊组合。

**R311** [独立报价](ECONOMY_PROPOSAL.md#在游戏里查看独立报价)首测覆盖率约 7.1%（`249/3,784 → 269/3,812`），详见[实测范围](RESULTS.md#r311-国内独立报价)。R312 取消整市场 × 整商品排除后，待实机复测新覆盖率。按[总计划 §2.4](MASTER_PLAN.md#24-按主题重读)复核原文 00–03 的快照、路线、调度与交接约束；优化须保留发布前复核与按游戏周调度。

**R305** 已在 Steam 原目录配合 V3 Performance 0.5.4 完成默认单机双开、热切只读、全程只读对照及回滚。默认链固定推迟 9 秒初始化图形界面（R312 已支持读取 `V3Performance/chain_dll.txt` 自定义链名），其他启动速度和长期经济效果待验证。新构建留在本地 `dist/`，**已发布版本仍为 v0.1.1**，见[实测结果](RESULTS.md#r305-经济修复与联合验证)与[更新记录](CHANGELOG.md)。
