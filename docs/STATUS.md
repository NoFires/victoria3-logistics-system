# 当前状态与下一步

**简体中文** | [English](en/STATUS.md) · [首页](../README.md) · [总计划](MASTER_PLAN.md) · [实测结果](RESULTS.md) · [验收规程](BENCHMARKING.md) · [更新记录](CHANGELOG.md)

**2027-01-02 · R315 / V3MF v2 迁移（未发布） · [v0.1.1](https://github.com/NoFires/victoria3-logistics-system/releases/tag/v0.1.1) · Victoria 3 1.15.3**

v0.1 归档玩家包已在原版 1.15.3 完成市场、筛选、州面板、地图、同档重载与短程模拟实测（当时 `v0.1` 默认双关），进程正常退出。主干自 R303 起默认开启单机物流经济（`economy_beta=1`、`economy_settle=1`，联机拒写）。**未发布主干已完成面向 V3ModFramework (V3MF v2) 的插件架构与双包工具链迁移（独立过渡版 `version.dll + freight/freight.dll` 仍完整保留），已发布版本仍为 `v0.1.1`。第一版仍在验收，第二版成交价继续严格冻结。**

V3MF v2 插件模式采用两阶段启动与双清单契约（`min_api_version=2`、`V3MF_FLAG_REQUIRE_BUILD | V3MF_FLAG_EARLY_INIT`、`capabilities=["hook","gfx","config","content"]` / PE `"hook,gfx,config,content"`、`optional_dependencies=["v3_memory","v3_simulation","v3_rendering"]`）：Phase 1（`is_early_init_phase`）复用宿主 `api->exe_sha256()` 跳过 100 MB 磁盘哈希、只读无损迁移旧 `binaries\freight\`（写 `.legacy_migrated` 不改旧目录），并拆出 `PrepareEmbeddedPreVfs` 经 `InstallSafe` 挂接 `MountData`/`PreEnumerateAssets` 及 VFS 负缓存失效；Phase 2（`V3MF_EVENT_MAIN_READY`）解包 `data/`、注册 `v3mf.config.v1` 10 项玩家设置（经 `.v3mf_config_seeded` 两态无损播种，不覆盖老玩家已关闭的经济开关）、安装 Overlay 并注册只读 `freight.shadow_valuation.v1`（第二版成交价仍冻结）。资源、配置与会话通过双后端适配器优先对接 `v3mf.vfs.v1`、`v3mf.config.v1` 与 `v3perf.{session,gui,game}.v1`（直引 `v3mf_services.h` 对齐 `uint8_t` ABI）；`v3mf.gfx.v1` 与 `v3mf.map_overlay.v1` 适配路径已保留，但当前默认 `preferV3mfGfxService = false`、`preferV3mfMapOverlayService = false`，使用本地受保护 DXGI / `CArrow`（待 `V3Performance` PR #39 发版且 `v3mf.map_overlay.v1` 接线后再启用共享渲染）。服务缺失/撤销或独立版均无缝降级回本地后端（`LOAD_LIBRARY_SEARCH_SYSTEM32` 动态加载 `d3d11.dll`/`D3DCOMPILER_47.dll`/`dwmapi.dll`、0 静态图形导入、8,192 槽 `RibbonCache` + 设备丢失永久保活 `RetiredArrowSlots`、`freight.ini`），插件检查点直落 `<pluginDir>/state/<world_key>/`。经济写与恢复入口统一叠加宿主联机状态与 `1.15.3` 本地双位（`0x05C9D578` + `0x05C9D6D0`）fail-closed 校验。

构建、部署、打包与双包 CI 已同步支持零源码目录切换：`native/build.ps1 -Plugin`、`deploy.ps1 -Plugin` 与 `tools/package_release.py --plugin` 均支持 `-FrameworkDirName`/`--framework-dir`（默认 `V3Performance`，下一期更名可直接切 `V3ModFramework`）；`package_release.py --plugin` 输出独立校验单 `SHA256SUMS-plugin.txt`（独立包维持 `SHA256SUMS.txt` 互不覆盖），支持可选 `--v3mf-sdk` 联动 `v3mf_build.py --check-plugin` 并对齐 `NoFires/victoria3-performance-improvement` PR #33/#38（已合入 `main` 并发布 `v0.6.0`；`gfx.c` 主交换链过滤与静默设备重置修复见 [PR #39](https://github.com/NoFires/victoria3-performance-improvement/pull/39)）的 `gfx` 双清单能力门控；`.github/workflows/release.yml` 与 `tools/release_notes.py --plugin-archive` 覆盖双包构建、校验与发布。**验证边界（实测口径）**：本机无 MSYS2 UCRT64，当前离线实测仅覆盖纯 Python 打包/PE 门控（含对 `v0.6.0` `v3mf_build.py --check-plugin` 规则的合成夹具交叉验证）、发布说明与 `tools/check_docs.py`；真实 DLL 编译、C++ 单测与实产物 `--check-plugin`/`doctor D004` 依赖 MSYS2 UCRT64 或 Win64 CI；V3MF v2 早期 `<50 ms` 耗时、`MountData`/VFS 与宿主 `cp_window()` 实机时序、与 `v0.6.0` / PR #39 宿主实机共存及 A01–A27 重绑**尚未实机验证**。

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

**R315 / V3MF v2 迁移** 完成 V3ModFramework v2 两阶段启动、双后端服务适配（默认 `preferV3mfGfxService = false`、`preferV3mfMapOverlayService = false`，保留本地受保护 DXGI / `CArrow`）、双清单 PE 能力门控、`deploy.ps1 -Plugin`、双包 CI 与中英文文档同步，同时保留独立过渡版（详见[更新记录](CHANGELOG.md)与[贡献指南](CONTRIBUTING.md)）。上游 `V3Performance` PR #33/#38 已合入并发布 `v0.6.0`（`gfx.c` 主交换链过滤与静默设备重置修复见 [PR #39](https://github.com/NoFires/victoria3-performance-improvement/pull/39)）。真实 DLL 编译/C++ 单测需 MSYS2 UCRT64 或 Win64 CI；插件模式实机 `MountData`/VFS 时序、早期耗时与 A01–A27 联验待 PR #39 发版及 `v3mf.map_overlay.v1` 接线后统一执行。

**R314** 复核原始资料 00–03 的生命周期、快照、路线、缓存与分层测试。离线通过 17 组 C++ 测试，含 1,520 项运力断言。六州环网容量 100 → 101 时合计承运 150 → 151。双州港口受限时海运 20、公路 80。混合订单产销平衡时恢复基价。线程延迟与正常处理对照 20 周，逐周计划摘要相同。以上均为离线样例，不代表实际存档结果。**切换条件保持不变**，先与 [V3 Performance #26](https://github.com/NoFires/victoria3-performance-improvement/issues/26) 核实投资估价、实际扣款与承运人入账，再共同切换成交价。

**R311** [独立报价](ECONOMY_PROPOSAL.md#在游戏里查看独立报价)首测覆盖率约 7.1%（`249/3,784 → 269/3,812`），详见[实测范围](RESULTS.md#r311-国内独立报价)。R312 取消整市场 × 整商品排除后，待实机复测新覆盖率。按[总计划 §2.4](MASTER_PLAN.md#24-按主题重读)复核原文 00–03 的快照、路线、调度与交接约束；优化须保留发布前复核与按游戏周调度。

**R305** 已在 Steam 原目录配合 V3 Performance 0.5.4 完成默认单机双开、热切只读、全程只读对照及回滚。默认链固定推迟 9 秒初始化图形界面（R312 已支持读取 `V3Performance/chain_dll.txt` 自定义链名），其他启动速度和长期经济效果待验证。R314/R315 产物仅本地验证，**已发布版本仍为 v0.1.1**，见[实测结果](RESULTS.md#r305-经济修复与联合验证)与[更新记录](CHANGELOG.md)。
