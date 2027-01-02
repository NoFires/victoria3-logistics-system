# 当前状态与下一步

**简体中文** | [English](en/STATUS.md) · [首页](../README.md) · [总计划](MASTER_PLAN.md) · [经济 v2 路线图](ECONOMY_ROADMAP_V2.md) · [仓储设计](WAREHOUSE_DESIGN.md) · [实测结果](RESULTS.md) · [验收规程](BENCHMARKING.md) · [更新记录](CHANGELOG.md)

**2027-01-03 · R316 / V3MF 深度适配 + 经济 v2 与仓储离线原型（未发布） · [v0.1.1](https://github.com/NoFires/victoria3-logistics-system/releases/tag/v0.1.1) · Victoria 3 1.15.3**

v0.1 归档玩家包已在原版 1.15.3 完成市场、筛选、州面板、地图、同档重载与短程模拟实测（当时 `v0.1` 默认双关），进程正常退出。主干自 R303 起默认开启单机物流经济（`economy_beta=1`、`economy_settle=1`，联机拒写）。**未发布主干已完成面向已完成 V3ModFramework (`v0.6.0` / PR #39 / PR #40 / PR #42) 的深度运行时适配、双包工具链加固（独立过渡版 `version.dll + freight/freight.dll` 仍完整保留），以及[经济系统深度完善路线图 (v2+)](ECONOMY_ROADMAP_V2.md)与[仓储系统可行性架构](WAREHOUSE_DESIGN.md)双语白皮书及离线 C++20 原型引擎，已发布版本仍为 `v0.1.1`。第一版默认单机写入零改动且仍在验收，第二版成交价继续严格冻结。**

V3MF v2 插件模式采用分阶段启动与双清单契约（`min_api_version=2`、`V3MF_FLAG_REQUIRE_BUILD | V3MF_FLAG_EARLY_INIT`、`capabilities=["hook","gfx","config","content","gui"]` / PE `"hook,gfx,config,content,gui"`、`optional_dependencies=["v3_memory","v3_simulation","v3_rendering","v3mf-overlay"]`；22 份镜像 SDK 头文件已逐字节同步自上游并可经 `package_release.py --check-sdk-headers` 验证）：Phase 1（`is_early_init_phase`）复用宿主 `api->exe_sha256()`、只读无损迁移旧 `binaries\freight\`（`.legacy_migrated`）并执行 `PrepareEmbeddedPreVfs`；Phase 2（`V3MF_EVENT_MAIN_READY`）解包 `data/`、无损播种 `v3mf.config.v1` 10 项设置（`.v3mf_config_seeded`）、安装 Overlay、注册只读 `freight.shadow_valuation.v1`（扩展 `ShadowValPublishMeta`）与只读控制台命令 `freight [status | panel [show|hide|toggle|status]]`；`V3MF_EVENT_PLUGINS_LOADED` 阶段补探可选服务并延迟绑定可选只读 `v3mf.panel.v1`（`V3mfPanelAdapter`，主线程 `on_frame` 2 参 `poll` 驱动、纯 ASCII/UTF-8 127B 截断、隐藏期零构帧，拒授 `gui` 或无 `v3mf-overlay` 静默降级）。图形宿主新增 `v3mf_gfx_host=auto|on|off`（默认 `auto`，插件模式优先 `v3mf.gfx.v1` 避免与 `v3mf-overlay` 发生 `Present` Hook 冲突，修复 COM 设备同址复活与 `ResizeBuffers` 后即时健康探针，回退路径加 `query_hook` 防撞；`off` 强制本地 DXGI）；**`preferV3mfMapOverlayService` 严格锁死 `false`**（上游 `c4b329e` 实证 `g_mo.has_backend == 0`，继续使用本地 8,192 槽 `CArrow` 池，并预留 `hostGfxCouplesMapOverlayLost`）。同时补齐 `v3perf.{session,gui}.v1` 级联撤销防悬垂、`mp_flag_alt == UINT8_MAX` 严格 fail-closed、`v3mf.gui_vars.v1::mark_dirty()` 二级兜底、`v3mf.memory.v1` 内存诊断、`V3MF_EVENT_CONFIG_RELOAD` Present 邮箱热重载、`v3mf.log` 限频镜像及 `HandleProcessExit` 零锁退出保护。

离线演化原型与架构文档（严格隔离，零触碰 `native_economy_write.h`）：战区 B 交付纯标准 C++20 离线经济内核 `native/src/economy_v2_model.h` + 15 组单测 `native/test/test_economy_v2_model.cpp`（接入 `build_tests.ps1` Bucket A，覆盖三层耦合、BSP 顺序无关连续加权水注、128-bit 溢出保护与跨模块 Mode B 守恒）；战区 C 交付确定性仓储引擎 `native/src/warehouse_model.h` + 多分支防串档持久化 `native/src/warehouse_persistence.h` + 15 组单测 `native/test/test_warehouse_model.cpp`（接入 Bucket D，覆盖正交库容、3 重腐损黑洞阻断、7 重反刷钱锁与三态幂等 S/L）。**验证边界（实测口径）**：本机无 MSYS2 UCRT64，离线实测覆盖纯 Python 打包/PE COFF/22 头 SDK/CI 7 档/文档检查及便携 Zig Clang GNU (`-Werror`) + MSVC 2022 (`/W4 /WX`) 双编译器离线单测；完整 UCRT64 DLL 编译、`native/build_tests.ps1` 全量及真实产物 `--check-plugin`/`doctor D004` 需 MSYS2 UCRT64 或 Win64 CI；V3MF 实机启动耗时、与 `v3mf-overlay` 同屏共存、真实设备恢复及 A01–A27 重绑**尚未实机验证**。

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

**R316 / V3MF 深度适配 + 经济 v2 与仓储离线原型** 同步全部 22 份上游 V3MF SDK 头文件（`c4b329e`），完成运行时核心 R1–R5、PR #39 图形宿主复活/健康探针与 `v3mf_gfx_host=auto`（与 `v3mf-overlay` 零冲突，`preferV3mfMapOverlayService` 仍锁死 `false`）、PR #40 可选只读 `v3mf.panel.v1`（双清单升 5 项能力含 `gui`、`optional_dependencies` 增 `v3mf-overlay`）与 PE COFF/`--check-sdk-headers` 加固，并落地[经济系统深度完善路线图 (v2+)](ECONOMY_ROADMAP_V2.md)（`economy_v2_model.h`）与[仓储系统可行性架构](WAREHOUSE_DESIGN.md)（`warehouse_model.h` + `warehouse_persistence.h`）离线 C++20 原型及 `build_tests.ps1` 归桶。真实 UCRT64 DLL 编译与整套 `build_tests.ps1` 需 MSYS2 UCRT64 或 Win64 CI；插件模式实机同屏共存、`MountData`/VFS 时序与 A01–A27 联验待真机执行。

**R315 / V3MF v2 迁移** 完成 V3ModFramework v2 两阶段启动、双后端服务适配、双清单 PE 能力门控、`deploy.ps1 -Plugin`、双包 CI 与中英文文档同步，同时保留独立过渡版（详见[更新记录](CHANGELOG.md)与[贡献指南](CONTRIBUTING.md)）。

**R314** 复核原始资料 00–03 的生命周期、快照、路线、缓存与分层测试。离线通过 17 组 C++ 测试，含 1,520 项运力断言。六州环网容量 100 → 101 时合计承运 150 → 151。双州港口受限时海运 20、公路 80。混合订单产销平衡时恢复基价。线程延迟与正常处理对照 20 周，逐周计划摘要相同。以上均为离线样例，不代表实际存档结果。**切换条件保持不变**，先与 [V3 Performance #26](https://github.com/NoFires/victoria3-performance-improvement/issues/26) 核实投资估价、实际扣款与承运人入账，再共同切换成交价。

**R311** [独立报价](ECONOMY_PROPOSAL.md#在游戏里查看独立报价)首测覆盖率约 7.1%（`249/3,784 → 269/3,812`），详见[实测范围](RESULTS.md#r311-国内独立报价)。R312 取消整市场 × 整商品排除后，待实机复测新覆盖率。按[总计划 §2.4](MASTER_PLAN.md#24-按主题重读)复核原文 00–03 的快照、路线、调度与交接约束；优化须保留发布前复核与按游戏周调度。

**R305** 已在 Steam 原目录配合 V3 Performance 0.5.4 完成默认单机双开、热切只读、全程只读对照及回滚。默认链固定推迟 9 秒初始化图形界面（R312 已支持读取 `V3Performance/chain_dll.txt` 自定义链名），其他启动速度和长期经济效果待验证。R314/R315 产物仅本地验证，**已发布版本仍为 v0.1.1**，见[实测结果](RESULTS.md#r305-经济修复与联合验证)与[更新记录](CHANGELOG.md)。
