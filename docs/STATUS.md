# 当前状态与下一步

**简体中文** | [English](en/STATUS.md) · [首页](../README.md) · [总计划](MASTER_PLAN.md) · [实测结果](RESULTS.md) · [验收规程](BENCHMARKING.md) · [更新记录](CHANGELOG.md)

**2027-01-01 · R315 · [v0.1.1](https://github.com/NoFires/victoria3-logistics-system/releases/tag/v0.1.1) · Victoria 3 1.15.3**

v0.1 归档玩家包已在原版 1.15.3 完成市场、筛选、州面板、地图、同档重载与短程模拟实测（当时 `v0.1` 默认双关），进程正常退出。主干自 R303 起默认开启单机物流经济（`economy_beta=1`、`economy_settle=1`，联机拒写）。**R315 完成初步 V3ModFramework 插件模式迁移（独立过渡版 `version.dll + freight/freight.dll` 仍完整保留），暂未部署与同构建实机重验。第一版仍在验收，第二版冻结。**

R315 新增 `native/build.ps1 -Plugin` 与 `tools/package_release.py --plugin`，输出 `V3Performance/plugins/v3_freight/{v3_freight.dll, plugin.json, LICENSE, THIRD_PARTY_NOTICES.txt}`。插件动态加载 `d3d11.dll`、`D3DCOMPILER_47.dll`、`dwmapi.dll`（`LOAD_LIBRARY_SEARCH_SYSTEM32`）满足 V3MF 严格 PE 导入白名单；统一通过 `hook_backend.h` 适配 V3MF `hook_safe`/`hook_raw` 与独立 MinHook；原版市场/州物流面板（含 GORA 1.4.9）与 ImGui 调试 UI（`VK_INSERT`）均完整保留。可编辑资源（`assets/`、`native-gui/` 含 `.defaults/`、`data/`、`EDITING_RESOURCES.txt` 与内容寻址 `*.zip`）全部落在 `api->plugin_dir_utf8()` 指向的插件目录，首次启动只读无损迁移旧 `binaries\freight\` 中用户修改过的文件并写入 `.legacy_migrated` 标记（不改旧目录）。`1.15.3` 联机拒写升级为双联机状态位 fail-closed 校验（`0x05C9D578` `mp_role` + `0x05C9D6D0` `GameIsMultiplayer`），并预注册只读无锁固定槽池服务 `freight.shadow_valuation.v1`（第二版成交价仍冻结）。性能框架侧协同改造追踪在 `NoFires/victoria3-performance-improvement` Draft PR #33（含 `V3Performance` → 清理旧 `V3ModFramework` → 更名最终 MOD 框架目录三步收敛路线）；**待 PR #33 Phase 0 两阶段启动落地后，插件模式才能保证 `MountData` 必在 VFS 枚举前挂入**。

R312 的周模型此前仅在单元测试运行。R314 将[只读周试算](ECONOMY_PROPOSAL.md#在游戏里查看独立报价)接到已提交的单机计划之后，默认只保留会话内状态。没有可跨进程验证的原生战役 ID，只有明确为同一战役指定 `V3_FREIGHT_SHADOW_CAMPAIGN` 才读写磁盘检查点。游戏成交仍走第一版，跨州试算不产生真实支付。部署前核对 V3 Performance 加载链。

## 优先顺序

| 顺序 | 问题与证据 | 下一步与通过条件 |
|---|---|---|
| 1 | [R310 实测](RESULTS.md#r310-采集耗时与绕行分摊)命令线程单次 281–391 ms。R314 已将快照和预计算结果一起交给界面。周试算采用有界非阻塞队列（上限 8 周），队满时限频告警并重置影子 epoch，绝不阻塞模拟命令线程。 | 同档对照 1、3、5 速的逐周计划和库存，核对命令线程各段、排队等待及模型耗时，复测复杂环网。 |
| 2 | R305 关闭价格影响后恢复 265 州，跨年残差未重验。R312–R315 已补 `PriceRestoreStats`、双联机状态位（`0x05C9D578` + `0x05C9D6D0`）fail-closed 与停写 `Disable()`，**尚缺实机跨年与长期证据**。 | 用同档同日对照复核停写后跨年残差和联机拒写。3B 继续追踪十年销售占比（`<2%`）、0 超卖、铁路净利与收敛。 |
| 3 | [A25 性能](RESULTS.md#性能与缓存)未过。R312 已补 Robin-Hood 哈希探测、隐藏 ImGui 跳过绘制、`VRAM PERF` 采样、满池驱逐计入帧预算与筛选瞬态容忍，**尚缺实机复测**。 | 用同一构建补齐六个可见窗口（每窗 ≥65 秒）和无 Freight 对照，正式 Present P95 增量 ≤ 2 ms，模拟降幅 ≤ 5%。 |
| 4 | A12 缺岸端未定位；A24 代码层已补 `ResizeBuffers`/设备丢失重建与原子状态，但真实设备恢复、跨档与回主菜单**仍未实机验证**。 | 定位当前版本岸线选择依据；新档须采到新世界快照并完成提交，真实 DXGI 设备恢复须验证旧资源不复用。 |
| 5 | GORA 四模实机停留在旧构建，部分部署和改图仅隔离证据；R312 已补齐部署事务回滚与 CI 离线单测，**未统一重绑 A01–A27**。 | 用同一目标构建重验四模、改图、换装与回滚，逐项补齐 A01–A27。 |

## 最近交接

**R315** 初步完成面向 V3ModFramework 的插件模式迁移并保留独立过渡版（详见[更新记录](CHANGELOG.md)与[贡献指南](CONTRIBUTING.md)）。依赖 Draft PR #33 Phase 0 两阶段启动落地后再做插件模式实机 `MountData`/VFS 时序与 A01–A27 联验。

**R314** 复核原始资料 00–03 的生命周期、快照、路线、缓存与分层测试。离线通过 17 组 C++ 测试，含 1,520 项运力断言。六州环网容量 100 → 101 时合计承运 150 → 151。双州港口受限时海运 20、公路 80。混合订单产销平衡时恢复基价。线程延迟与正常处理对照 20 周，逐周计划摘要相同。以上均为离线样例，不代表实际存档结果。**切换条件保持不变**，先与 [V3 Performance #26](https://github.com/NoFires/victoria3-performance-improvement/issues/26) 核实投资估价、实际扣款与承运人入账，再共同切换成交价。

**R311** [独立报价](ECONOMY_PROPOSAL.md#在游戏里查看独立报价)首测覆盖率约 7.1%（`249/3,784 → 269/3,812`），详见[实测范围](RESULTS.md#r311-国内独立报价)。R312 取消整市场 × 整商品排除后，待实机复测新覆盖率。按[总计划 §2.4](MASTER_PLAN.md#24-按主题重读)复核原文 00–03 的快照、路线、调度与交接约束；优化须保留发布前复核与按游戏周调度。

**R305** 已在 Steam 原目录配合 V3 Performance 0.5.4 完成默认单机双开、热切只读、全程只读对照及回滚。默认链固定推迟 9 秒初始化图形界面（R312 已支持读取 `V3Performance/chain_dll.txt` 自定义链名），其他启动速度和长期经济效果待验证。R314/R315 产物仅本地验证，**已发布版本仍为 v0.1.1**，见[实测结果](RESULTS.md#r305-经济修复与联合验证)与[更新记录](CHANGELOG.md)。
