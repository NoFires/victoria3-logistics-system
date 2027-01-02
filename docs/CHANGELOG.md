# 更新记录

**简体中文** | [English](en/CHANGELOG.md) · [首页](../README.md) · [当前状态](STATUS.md) · [实测结果](RESULTS.md) · [引擎说明](ENGINE_RE_NOTES.md)

按里程碑记录影响玩家和开发者的变化。R 编号代表项目轮次。适配版本见[引擎说明](ENGINE_RE_NOTES.md)，当前限制见[实测结果](RESULTS.md)。

## 未发布 · R316 · 2027-01-03

- **V3MF 22 份 SDK 头文件同步与双清单 5 能力升级（保留独立过渡版零回归）**：将 `native/third_party/v3mf/` 与上游 `v0.6.0` / PR #39 / PR #40 / PR #42 全部 **22 份** SDK 头文件逐字节对齐（新增 `v3mf_panel.h` 与 `v3mf_panel_clients.h`，更新 `v3mf.h` 头注释）；双清单升级为 5 项能力 `["hook","gfx","config","content","gui"]`（PE `"hook,gfx,config,content,gui"`）及 `optional_dependencies` 增 `"v3mf-overlay"`（拒授 `gui` 仍正常加载并静默降级，`v3_freight.dll` 仍保持 0 静态图形导入与 0 禁止动态运行库）。`tools/package_release.py` 加固 PE64 COFF（`IMAGE_FILE_DLL`、`1..96` 节、`<= 128 MiB`、`e_lfanew >= 0x40`）并新增 `--check-sdk-headers --v3mf-sdk <path>` 校验 22 份镜像头 SHA-256；`native/build.ps1` 支持可选 `-V3mfSdk`。
- **运行时核心加固（R1–R5）、PR #39 图形复活与 PR #40 可选只读面板**：
  - `v3mf_plugin.{h,cpp}` 与 `log.{h,cpp}` 补齐 `v3perf.{session,gui}.v1` 级联撤销防悬垂、`mp_flag_alt == UINT8_MAX` 严格 fail-closed、`v3mf.gui_vars.v1::mark_dirty()` 二级零权限兜底、`v3mf.memory.v1` 进程内存诊断（`RAM PERF` 与 `Diagnostics` 1s 节流显示）、`HandleSessionReset` 单调去重与 `'I'/'l'` 非破坏边沿不误清快照、`ShadowValPublishMeta` 重载、`V3MF_EVENT_CONFIG_RELOAD` 经 Present 线程邮箱热重载（保护未完成 `.v3mf_config_seeded` 播种）、只读控制台命令 `freight [status | panel [show|hide|toggle|status]]`、锁外防递归 `v3mf.log` 限频镜像及 `HandleProcessExit` 零 `unregister_command`/`off_frame` 防退出死锁；清理 `embedded_assets.cpp` 冗余声明并补 Phase 1 `v3mf.vfs.v1` 撤销单测。
  - `gfx_host_adapter.{h,cpp}`、`map_overlay_adapter.{h,cpp}` 与 `overlay.{h,cpp}` 新增 `v3mf_gfx_host=auto|on|off`（插件模式默认 `auto` 优先 `v3mf.gfx.v1`，消除与 `v3mf-overlay` 的 `Present` Hook 冲突；`off` 强制本地 DXGI），补齐 COM 设备同址复活（`OnHostDeviceRebuilt`）、`ResizeBuffers` 后即时健康探针（`ProbeCurrentDeviceHealth`）及本地回退路径 `api->query_hook` 防撞；**`preferV3mfMapOverlayService` 仍严格锁死 `false`**（上游 `c4b329e` 实证 `g_mo.has_backend == 0`），预留 `hostGfxCouplesMapOverlayLost` 与对应回归单测。
  - 新增 `v3mf_panel_adapter.{h,cpp}` 与 `v3mf_panel_adapter_tests.cpp`（接入 `build.ps1` 与 `build_tests.ps1` Bucket E）：仅在 `V3MF_EVENT_PLUGINS_LOADED` 延迟绑定、宿主主线程 `on_frame` 2 参 `poll` 驱动、纯 ASCII/UTF-8 127B 安全截断、隐藏期清行零构帧、撤销/退出 0 `destroy()`/0 `off_frame()`。
- **经济系统深度完善方案（v2+）与离线 C++20 原型（零触碰第一版写入 `native_economy_write.h`）**：新增中英双语[经济系统深度完善路线图 (v2+)](ECONOMY_ROADMAP_V2.md)（`docs/en/ECONOMY_ROADMAP_V2.md`）以及纯标准 C++20 离线内核 `native/src/economy_v2_model.h` + 15 组单测 `native/test/test_economy_v2_model.cpp`（接入 `build_tests.ps1` Bucket A），覆盖三层海陆国际耦合、顺序无关 BSP 连续加权水注、portable 128-bit 溢出保护与跨模块 Mode B 守恒；第二版成交价在 7 项实机准入 Gate 达标前严格冻结。
- **仓储系统可行性架构与确定性引擎原型**：新增中英双语[仓储系统可行性与架构设计](WAREHOUSE_DESIGN.md)（`docs/en/WAREHOUSE_DESIGN.md`）以及纯标准 C++20 确定性仓储引擎 `native/src/warehouse_model.h` + 多分支内容寻址伴生持久化 `native/src/warehouse_persistence.h` + 15 组单测 `native/test/test_warehouse_model.cpp`（接入 `build_tests.ps1` Bucket D），覆盖正交去重库容、3 重腐损黑洞阻断、7 重反刷钱铁锁、Mode A/B 跨模块契约与三态幂等 S/L。
- **验证边界**：纯 Python 打包/PE COFF/22 头 SDK/CI 7 档/文档校验与双编译器（便携 Zig Clang GNU `-Werror` + MSVC 2022 `/W4 /WX`）离线 C++ 单测已实测通过；完整 MSYS2 UCRT64 构建/`build_tests.ps1` 与真机 `Victoria 3 1.15.3` + `v3mf-overlay` 同屏联验尚待执行，公开版本仍为 `v0.1.1`。

## 未发布 · R315 · 2027-01-01 至 2027-01-02

- **V3ModFramework (V3MF v2) 两阶段启动与双清单对齐（保留独立过渡版 `version.dll + freight/freight.dll`）**：双清单升级为 `min_api_version=2`、`V3MF_FLAG_REQUIRE_BUILD | V3MF_FLAG_EARLY_INIT`（`early_init: true`、`require_build: true`）、`capabilities=["hook","gfx","config","content"]`（PE `"hook,gfx,config,content"`）与 `optional_dependencies=["v3_memory","v3_simulation","v3_rendering"]`；Phase 1（`is_early_init_phase`）复用宿主 `api->exe_sha256()` 跳过 100 MB 磁盘哈希、只读无损迁移旧 `binaries\freight\`（写 `.legacy_migrated` 不改旧目录）并拆出 `PrepareEmbeddedPreVfs` 仅挂 `MountData`/`PreEnumerateAssets`（`InstallSafe`）；Phase 2（`V3MF_EVENT_MAIN_READY`）解包 `data/`、初始化 Overlay 与只读 `freight.shadow_valuation.v1`（第二版成交价保持冻结），并订阅 `V3MF_EVENT_SESSION_RESET`/`SERVICE_REMOVED`/`CONFIG_CHANGED`/`PROCESS_EXIT`。
- **双后端服务适配与平滑降级**：新增双后端适配层优先接入 `v3mf.vfs.v1` + `v3perf.game.v1::invalidate_vfs_neg_cache()`、`v3mf.config.v1`（10 项玩家设置经 `.v3mf_config_seeded` 两态无损播种，不覆盖老玩家已关的经济开关）及 `v3perf.{session,gui,game}.v1`（直引 `v3mf_services.h` 修正 `uint8_t` ABI）；`v3mf.gfx.v1`（共享 DXGI/`WndProc`/`VK_INSERT`，插件持自有 `ImGuiContext`，隐藏零构帧）与 `v3mf.map_overlay.v1`（声明式视图批次/帧预算/会话代号）适配路径已保留，但当前默认 `preferV3mfGfxService = false`、`preferV3mfMapOverlayService = false`（使用本地受保护 DXGI / `CArrow`，待 `V3Performance` PR #39 发版且 `v3mf.map_overlay.v1` 接线后再启用共享渲染）。服务缺失/撤销或独立版平滑降级回本地后端（`LOAD_LIBRARY_SEARCH_SYSTEM32` 动态加载 `d3d11.dll`/`D3DCOMPILER_47.dll`/`dwmapi.dll`、0 静态图形导入、8,192 槽 `RibbonCache` + 设备丢失永久保活 `RetiredArrowSlots`、`freight.ini`）。`hook_backend.h` 统一 `InstallSafe`/`Raw` 封装；原版市场/州面板（含 GORA 1.4.9）与排序热路径补齐静态原子槽、异常隔离与 `NotifyGuiDirty()`。
- **插件目录自包含、安全边界与去嵌套**：可编辑资源（`assets/`、`native-gui/` 含 `.defaults/`、`data/`、`EDITING_RESOURCES.txt` 与 `*.zip`）全部经 `api->plugin_dir_utf8()` 落于插件目录，检查点直落 `<pluginDir>/state/<world_key>/` 消除冗余 `freight\` 嵌套；所有经济写/恢复入口叠加 `v3perf.session.v1` 与 `1.15.3` 双状态位（`0x05C9D578` `mp_role` + `0x05C9D6D0` `GameIsMultiplayer`）fail-closed 拒写。
- **双包打包、PE 能力门控、零源码目录切换与 CI**：`native/build.ps1 -Plugin`、`deploy.ps1 -Plugin`（仅事务替换/卸载 4 受管文件并保留用户数据）与 `tools/package_release.py --plugin` 支持 `-FrameworkDirName`/`--framework-dir`（默认 `V3Performance`，下一期可零源码改切 `V3ModFramework`）；`package_release.py --plugin` 产出独立校验单 `SHA256SUMS-plugin.txt`、支持可选 `--v3mf-sdk` 联动 `v3mf_build.py --check-plugin` 并对齐 `V3Performance` `v0.6.0`（PR #33/#38 已合入；`gfx.c` 主交换链过滤与静默设备重置修复见 PR #39）`gfx` 双清单能力门控与全部 v2 清单校验；`release_notes.py` 新增可选 `--plugin-archive`（保持 4 参向后兼容）；`.github/workflows/release.yml` 在 PR 与发版均构建、核验并上传独立与插件双包。
- **验证边界**：纯 Python 打包/PE 门控/发布说明/文档测试已离线通过；完整 DLL 编译、C++ 单测与真产物 `--check-plugin`/`doctor D004` 依赖 MSYS2 UCRT64 或 Win64 CI；插件模式两阶段启动耗时、`MountData`/VFS 与 `cp_window()` 实机时序及 A01–A27 联验尚未实机执行，公开发布版本仍为 `v0.1.1`。

## 未发布 · R314 · 2026-12-31

- 修正环网扩容跳变、双州海运漏绕行和同州海侧重复归因。国内报价使用撮合后的国际收支和小数余量，铁路凭据保留运输方式。
- 接入后台只读周模型，按实收量估值，修正损耗限价、预算内部分成交、安全库存互运和残余路线选择。队列改为上限 8 周的有界非阻塞队列，队满时限频告警并重置影子 epoch（绝不阻塞模拟命令线程）。默认内存运行，显式战役绑定和读档限制见[经济方案](ECONOMY_PROPOSAL.md)。修正旧周误删和最新指针写入失败后的回滚。
- 失去单机证明时撤销写入计划。安装经济钩子失败时保留原函数。快照与预计算结果一并交接。设备恢复后退休已注册的箭头槽并重建缓存，退休槽和可用槽共用 8,192 个名额。
- 安装失败时逆序恢复引导和主体。恢复受阻时保留已核验的备份并报告路径。未改动 V3 Performance 的引导。

## 未发布 · R312 · 2026-12-31

- **经济与写安全**：新增 `kRvaGameIsMultiplayer`（`1.15.3` 为 `0x05C9D6D0`，`1.15.1` 置 `0` fail-closed）；`CommitPrice` 改用 `std::atomic_ref<int64_t>`；`RestorePrices` 复验会话并返回 `PriceRestoreStats`；挂钩部分失败时执行 `MH_DisableHook + MH_RemoveHook` 回滚；`EconomySettings::Read` 与 `LoadSettings` 剥离首行 UTF-8 BOM、裁剪键值空白、`economy_settle` 支持布尔词，遇非法开关 fail-closed。修复 `grossInfraFallback` 纯模型归零、`hasSeaAccess` 内陆 `std::nullopt`、等容量覆盖与环网唯一最紧门 `P1 > P2`、绕行单调性与单端缺容五因守恒（容量单测增至 `1,120` 项通过）。
- **只读报价与 R308 影子闭环**：`1.15.3` 商品目录保留非正基价为 `0`（不伪造 `£1`）；取消整市场 × 整商品排除，扣除可核对 `statePairs` 并保留 `1e5` `externalRemainders`、标 `[mix]`/`[est]` 且不污染 `buyerShares` 基线；改用确定性千分单与余数追踪。新增 `freight_goods_profile.h`、`domestic_shadow_economy.h`、`shadow_state_store.h` 及两套单测（接入 `build_tests.ps1` 与 CI），实现 5 类物理参数、A/75-25/动态 C 并排对照、库存/停产链、`ShadowValuationSnapshot` 与 `<freightDir>/state/<world_key>/` 旁路检查点持久化。现行成交价、买单与 AI 估价不变。
- **性能与生命周期（待同构建实机重验）**：`CopyNativeSnapshot` 与 `BuildNativeTradeFacts` 增加分段计时，`SetPrecomputedFacts` 消除命令线程与 worker 双跑，`EconomyReadWindow` 去重合并；`variable_probe` 新增区间缓存与 Robin-Hood 桶探测；隐藏 ImGui 时跳过绘制并每 10 s 采样 `VRAM PERF`；筛选瞬态容忍防闪烁；满池驱逐计入帧预算。补齐 `ResizeBuffers` / 设备丢失池重建、原子状态与 `V3Performance/chain_dll.txt` 自定义链名读取。
- **工具链、部署与文档**：5 份构建/测试脚本清除个人路径并统一发现工具链，`build_tests.ps1` 新增 `-GameRoot`/`-CoreOnly` 并接入 CI 离线 C++ 核心单测；`deploy.ps1` 改为分块流式识别、SHA-256 核验与事务回滚；`package_release.py` 实现可复现原子 ZIP 与纯标准库 PE/RCDATA 校验；`release_notes.py` 支持双语渲染与按 tag 区分默认经济状态；`check_docs.py` 扩展源码路径与贡献者黑名单扫描，`agent_preflight.py` 加文件锁；补齐 `docs/en/ECONOMY_PROPOSAL.md`。

## 未发布 · R311 · 2026-12-31

- 市场和州的商品货运提示增加[国内报价试算](ECONOMY_PROPOSAL.md#在游戏里查看独立报价)，显示到手价、卖方净价、单位运费和覆盖笔数。报价跟随实际订单和承运量，沿用单机游戏周更新。
- 运费按同一连通区域的买卖供需分摊，分别估算主路和绕行费用。固定价、本地专属、混有原版交易或无法核定分区的商品不参与。现行成交价、AI 估价和收付款不变。

## 未发布 · R310 · 2026-12-31

- 修复多种货物共用绕行线路时的分配偏差。按未运需求分配余量，并依据最终占用更新收发、海运和过境缺口。
- 减少每周重复读取和无关线路的计算，分别记录采集与计划耗时。[实机对照](RESULTS.md#r310-采集耗时与绕行分摊)覆盖切速和两组 70 天模拟。
- [离线运费试算](ECONOMY_PROPOSAL.md#部分到货如何核账)按承运比例折算货款。游戏中的买卖和入账规则不变。

## 未发布 · R309 · 2026-12-31

- 单机物流改为按游戏周生成计划。同周暂停、重试和界面刷新不会重复推进物流接入度。全图计算仍会阻塞模拟，见[实测与限制](RESULTS.md#r309-按游戏周计算与运费试算)。
- 用州修正汇总读取价格影响，避免把首条加成当作基础值。缺少价格数据时保留能独立核对的铁路运力与订单。
- 分别记录国内主路和绕行的实际分配量。加入按供需及支付能力分摊运费的离线用例，游戏仍使用第一版价格和运输买单。

## 未发布 · R305 · 2026-12-31

- 修正纯供需缺口误罚、冗余容量约束引发的分配跳变、断连州分走海运额度。受过境限制的国内货流可用剩余容量绕行一次。
- 区分铁路基建、实际卖量与全州余量。数据不可靠时暂停该州写入。停用价格影响后，只恢复同一世界中仍保留本插件写入值的缓存。
- 调整与 V3 Performance 默认链共存时的图形初始化时机，见[联合验证及限制](RESULTS.md#r305-经济修复与联合验证)。

## [v0.1.1](https://github.com/NoFires/victoria3-logistics-system/releases/tag/v0.1.1) · 2026-12-30 · R303

默认开启单机物流经济、一键解压玩家包、Win64 CI 自动发版、`MITNC-1.1` 许可与全套 `docs/en/` 双语文档对齐。

- 单机物流经济改为正式默认开启（不再标注为实验性）：`EconomySettings` 默认值调整为 `economy_beta=1`、`economy_settle=1`（联机或单机身份不明仍硬性拒写）；保留独立开关并在 `Insert → Diagnostics → Logistics Economy` 面板提供 `Reset economy to defaults` 与 `Read-only (off)` 快捷切换，同步更新 `native/test/economy_controls_tests.cpp` 与中英文文档。
- 对齐 V3 Performance 的一键解压发布结构：新增 `tools/package_release.py`、`tools/release_notes.py`、`tools/test_release_packaging.py` 与 `.github/workflows/release.yml`；后续 `v*` 标签由 GitHub Actions 自动编译并打包根目录含 `version.dll` 与 `freight/`（含 `freight.dll`、`LICENSE`、`THIRD_PARTY_NOTICES.txt`）的 Win64 玩家包及 `SHA256SUMS.txt`，玩家直接解压复制到 `binaries\` 即可（配合 V3 Performance 链式转发时只需改名为 `version_orig.dll`）。
- 对齐许可与文档规范：采用与 V3 Performance 一致的 **MIT + No Capture License（`MITNC-1.1`）**（新增根目录 [LICENSE](../LICENSE)）；精简 [AGENTS.md](../AGENTS.md)；新增全套英文文档 [docs/en/](en/STATUS.md) 并在全部 `docs/*.md` 与 `tools/check_docs.py` 中接入双向中英文切换校验。
- 修复 `native/src/proxy.cpp` 中 `GetFileVersionInfoByHandle` 的 64 位指针参数截断缺陷，并在 `tools/test_freight_loader.py` 补齐 64 位句柄转发与 `version_orig.dll` 改名加载回归。
- 为 `native/build.ps1` 增加 `-Toolchain` / `V3_TOOLCHAIN` / `.local/toolchain.txt` 工具链自动发现、前置 `PATH` 前捕获宿主 Python，并移除 x64 构建中无用的 32 位 `hde32.c`；`.gitignore` 新增 `/.local/` 与 `/release_out/`；`tools/check_docs.py` 新增 `--tag` 校验。

## 2026-12-30 · R302 文档与仓库整备

- 重构 [README](../README.md) 并新增 [English README](../README.en.md)，统一 `docs/` 顶部导航与实测口径。
- 将 `docs/transport/STATUS.md` 迁移至 [docs/STATUS.md](STATUS.md)，新增 [archive 说明](archive/README.md) 标注冻结的原始 starter 存档。
- 新增 `.gitattributes`、双语 `.github/ISSUE_TEMPLATE/bug_report.md` 与纯标准库文档校验脚本 `tools/check_docs.py`，补充 `.gitignore` 本地配置忽略项。
- 修正 `freight.ini` 范围说明、边费率与 `type4` 编号消歧、V3 Performance 链式转发未验证现状及硬编码工具链清单；本轮不改动 `v0.1` 二进制产物。

## [v0.1](https://github.com/NoFires/victoria3-logistics-system/releases/tag/v0.1) · 2026-12-30 · R301

首个公开版本，适用于 Windows x64 的 Victoria 3 1.15.3。原版市场和州面板可直接查看物流路线、筛选商品与检查物流接入度。经济写入默认关闭。

- 修复互相借道、下游阻塞后仍有运力却无法分配的问题。收发端受限时，中英文提示都引导比较两端。
- 市场和州视图共用运力报告。采集失败后限制重试频率，经济写入前再次核对世界与快照版本。
- 遇到未适配的游戏版本停用挂钩。核实交换链接口后才启用 `Present1`，修复单个钩子停用时的状态处理，缺少系统字体时回退。
- 遇到其他项目的引导停止安装，保留旧 Mod、播放集与配置。详见[安装说明](../README.md)。

## 2026-12-30 · R300 文档与复核

- 安装、使用与卸载合并到 [README](../README.md)。开发环境和协作规则移入[贡献指南](CONTRIBUTING.md)，[当前状态](STATUS.md)只列优先级与复验条件。
- 按构建区分原版、GORA、历史性能和经济证据。补充其他引导冲突、停写残差及两项[容量模型反例](RESULTS.md#容量模型反例)。本轮不改变运行行为。

## 2026-12-12 至 13 · R298–R299 · Victoria 3 1.15.3

- 默认适配 1.15.3，保留 1.15.1 独立配置。按原版逐州出口及交易方国家选路，允许显示可定向的部分海路。
- 兼容精确匹配的目录式 GORA UI+ 1.4.9 市场模板。减少商品表读取，隐藏调试面板时跳过空绘制。
- 修正过期计划、恰好 2% 被放行、分母缺失及原版附加买单未扣除等问题。区分运力需求、计划和实际写入。双关后价格恢复仍未通过。
- 容量求解按州增量更新，计时拆分为正式 Present 与地图阶段。补测同档重载与 20 轮缓存。

## 2026-11-12 至 13 · R294–R297 · Victoria 3 1.15.1

- 引入非铁路净基础设施、海侧上限、收发优先与过境分账、物流接入度和五项缺口。新增可选价格影响与本地运力买单。
- 原版面板显示接入度和提示，英文单商品按钮改为 `Single good`。引导加载损坏主体时记录失败并抑制系统模态弹窗。
- 旧轮次的性能、缓存和恢复结论已按后续审计缩小范围，详见[历史基线](RESULTS.md#历史基线与证据索引)。

## 早期开发与原始资料

从 CArrow 预览与 ImGui 原型迁移到原版市场和州面板，形成双 DLL、国内 Freight 需求账、原版国际贸易、实际样条和三层缓存。四份原始说明与当时的文本校验清单见[总计划 §2.4](MASTER_PLAN.md#24-按主题重读)。历史命令仅用于追溯。

需要查看整理前的完整文档时，在项目根目录用 `git show ea89789:docs/transport/WORKLOG.md`，同法可查当时的 `MASTER_PLAN.md`、`VIDEO_REFERENCE.md` 与 `docs/transport/ACCEPTANCE.md`。该提交的旧路径只存在于历史版本，勿恢复为当前操作指令。

> [!NOTE]
> 下述 `v3-analysis/checkpoints/...` 目录为作者本机未入库的外部备份归档名称，不在公开仓库内，也不随玩家包交付。

本机 `v3-analysis/checkpoints/` 中，`2026-12-30-r300-docs/before/` 保存 R300 原件，`2026-11-12-r294-economy-stage1/before/docs_backup/docs/transport/` 保存 R1–R293 早期记录。历史证据留在仓库外，不随玩家包交付。
