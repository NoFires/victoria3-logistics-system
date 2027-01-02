# 架构与货流口径

**简体中文** | [English](en/ARCHITECTURE.md) · [首页](../README.md) · [总计划](MASTER_PLAN.md) · [容量与经济写入](ECONOMY_DESIGN.md) · [经济 v2 路线图](ECONOMY_ROADMAP_V2.md) · [仓储设计](WAREHOUSE_DESIGN.md) · [引擎约束](ENGINE_RE_NOTES.md) · [验收规程](BENCHMARKING.md)

## 从一次选择到一条线路

| 环节 | 源码入口 | 约束 |
|---|---|---|
| 加载与资源 | 独立版：[proxy.cpp](../native/src/proxy.cpp) → [dllmain.cpp](../native/src/dllmain.cpp) → [embedded_assets.cpp](../native/src/embedded_assets.cpp)；V3MF v2 插件版：[v3mf_plugin.cpp](../native/src/v3mf_plugin.cpp) + [v3mf_config_bridge.cpp](../native/src/v3mf_config_bridge.cpp) + [v3mf_panel_adapter.cpp](../native/src/v3mf_panel_adapter.cpp) → [embedded_assets.cpp](../native/src/embedded_assets.cpp) | 独立版由 `version.dll` 转发系统导出，资源与日志位于 `binaries/freight/`。V3MF v2 插件版（`min_api_version=2`、`early_init`、`require_build`、`capabilities=["hook","gfx","config","content","gui"]`、`optional_dependencies` 含 `"v3mf-overlay"`）分阶段启动：Phase 1 复用宿主 `exe_sha256()`、只读无损迁移旧 `binaries/freight/`（`.legacy_migrated`）并仅执行 `PrepareEmbeddedPreVfs`（优先 `v3mf.vfs.v1` 并调 `v3perf.game.v1::invalidate_vfs_neg_cache()`）；Phase 2（`V3MF_EVENT_MAIN_READY`）解包 `data/`、经 `.v3mf_config_seeded` 无损播种 `v3mf.config.v1` 10 项设置、注册只读 `freight.shadow_valuation.v1` 与只读控制台命令 `freight`；`V3MF_EVENT_PLUGINS_LOADED` 延迟绑定可选只读 `v3mf.panel.v1`（仅宿主主线程 `on_frame` 驱动，拒授 `gui` 或缺失 `v3mf-overlay` 静默降级）。目录完全由 `api->plugin_dir_utf8()` 驱动（零源码适配 `V3Performance` / `V3ModFramework`），检查点直落 `<pluginDir>/state/<world_key>/`。 |
| 原版面板 | [native_gui.cpp](../native/src/native_gui.cpp) · [模板与本地化](../tools/native_gui.py) · [原版排序](../native/src/native_logistics_sort.cpp) | 在 VFS 冻结前挂载本机派生资源（含 GORA 1.4.9 精确兼容）。复用原版控件、商品详情、右键及窗口生命周期；插件模式通过 `v3perf.gui.v1`（撤销时经零权限 `v3mf.gui_vars.v1::mark_dirty()` 兜底）同步脏标记（独立版安全 no-op），排序热路径采用静态原子槽与异常隔离。 |
| 采集 | [native_snapshot.h](../native/src/native_snapshot.h) · [native_world_trade.h](../native/src/native_world_trade.h) · [州容量](../native/src/native_state_capacity.h) | 在验证窗口内复制世界、州、市场、商品和路网，前后复核身份。只读查看按 30 秒刷新，失败等 1 秒重试，换档、新请求和刚暂停可立即采集。经济写入按游戏时间调度。 |
| 计算 | [freight_worker.cpp](../native/src/freight_worker.cpp) · [native_trade_view.cpp](../native/src/native_trade_view.cpp) | `BuildNativeTradeFacts` 汇集原版记录、国内分配及容量输入。后台只读自有快照，过期结果丢弃。一个快照的市场与州视图共享同一份只读运力报告。 |
| 呈现 | [logistics_ui.cpp](../native/src/logistics_ui.cpp) · [logistics_session.cpp](../native/src/logistics_session.cpp) | `BuildNativeTradeView` 派生筛选结果，正式面板按当前可见窗口持有视图，悬停仅临时覆盖选择。 |
| 地图与渲染 | [ribbon_cache.h](../native/src/ribbon_cache.h) · [game.cpp](../native/src/game.cpp) · [overlay.cpp](../native/src/overlay.cpp) · [gfx_host_adapter.cpp](../native/src/gfx_host_adapter.cpp) · [map_overlay_adapter.cpp](../native/src/map_overlay_adapter.cpp) · [v3mf_panel_adapter.cpp](../native/src/v3mf_panel_adapter.cpp) | 插件模式默认 `v3mf_gfx_host=auto` 优先接入 `v3mf.gfx.v1`（共享 DXGI/`WndProc`/`VK_INSERT`，与 `v3mf-overlay` 零 Hook 冲突，支持 COM 设备同址复活与 `ResizeBuffers` 后即时健康探针；`v3mf_gfx_host=off` 或服务缺失时回退本地动态加载 D3D11，`LOAD_LIBRARY_SEARCH_SYSTEM32` 0 静态图形导入并带 `query_hook` 冲突门禁）；`preferV3mfMapOverlayService` 严格锁死 `false`（上游无生产 `CArrowObject` 后端），保持本地 8,192 槽 `RibbonCache` + 永久保活 `RetiredArrowSlots`。ImGui 与可选 `v3mf.panel.v1` 隐藏时零构帧且正式地图仍可用。 |
| 单机经济与离线原型 | [logistics_capacity.h](../native/src/logistics_capacity.h) → [native_economy_write.h](../native/src/native_economy_write.h)；离线原型：[economy_v2_model.h](../native/src/economy_v2_model.h) · [warehouse_model.h](../native/src/warehouse_model.h) · [warehouse_persistence.h](../native/src/warehouse_persistence.h) | 第一版按游戏小时整除 168 分期，所有写/恢复入口叠加 `v3perf.session.v1`（含 `mp_flag_alt == UINT8_MAX` fail-closed）与本地双位（`0x05C9D578` + `0x05C9D6D0`）拒写；第二版成交价保持冻结。经济 v2（[路线图](ECONOMY_ROADMAP_V2.md)）与仓储（[设计](WAREHOUSE_DESIGN.md)）当前仅作为纯标准 C++20 离线原型与单测独立演进，零触碰生产写路径。 |

## 商品数量从哪里来

**采集校验**　样条、国内路网、海侧地理和州运力只复制数值。在同一快照内，这四部分共用一次末尾复核。各次实际读到的重叠片段都保留，复核不跨越未观察的字节。独立解码仍自行复核，进入原生选择器前另行校验。建筑类型和路网表头只在本次采集中复用，仍逐项验证建筑句柄、等级和运行时节点。

**国际贸易**保留原版逐州出口记录和原版所选航线。1 个商品单位对应 100,000 个定点单位。1.15.3 多候选路线按交易对方国家选取，缺少完整几何仍保留已知货量。

**国内模型**先由[国内网络适配器](../native/src/native_domestic_model.h)按市场、州和商品分别汇总原版输入和输出，再各自整除 100 转为千分之一订单。令有效供给为本地产出加原版输入，有效需求为本地消费加原版输出。

```text
可供外运量 = max(有效供给 − 有效需求, 0)
目标输入量 = max(有效需求 − 有效供给, 0)
已分配输入 = 最终送达该州该商品的货流数量之和
未满足输入 = 目标输入量 − 已分配输入
```

[分配器](../native/src/freight.cpp)只对剩余供需按同市场、同商品求最小费用最大流，从最终流分解货运。使用当前可用陆路和本国港口航线，多枢纽共享州的供需上限。地面、已建铁路、海路、沿岸/内河、港内接驳的单位距离费率对应五项[模型参数](../native/src/freight.h) `costPerDistance = {1, 0.4, 0.25, 0.25, 1}`（当前国内适配器按地面 `0`、已建铁路 `1`、海路 `2`、港内接驳 `4` 建边，沿岸/内河样条并入对应原版连接）。展示时把国内千分量乘 100 对齐国际精度。

按物理枢纽分配时，先校验全图，在当前可用边上求连通分量。每组供需只为其活跃端点所在的分量建边。分量内没有订单的过境枢纽仍可通行，等价路线保持原边编号顺序。连通分量不跨快照复用。

| 读数 | 汇总方法 |
|---|---|
| 市场贸易量 | 原版商品量加国内最终分配量，每笔计一次。搜索或分类改变卡片，悬停不改变卡片。 |
| 州物流列 | 以当前州为起点或终点的商品量，每笔一次。方向、海陆筛选只改地图，混合路线按匹配区段显示。 |
| 商品占比 | 对应商品量除以全市场总量。筛选和悬停均保留全市场分母。 |
| 国内 Freight 需求账 | 分配前由原商品目标输入乘 `freightPerOrder`，分配后按相同系数换算满足量，差额保留。默认系数 1，不乘距离，不递归，不注册游戏商品。 |
| 工作量与费用 | 工作量为订单量 × 商品权重 × 距离。费用另按各段费率计算。两者均不进入正式贸易量卡和线宽。 |
| 物流接入度 LA | 容量模型按可运输的双向收发目标计算，经过容量限制，详见[经济设计](ECONOMY_DESIGN.md)。 |

例如某州目标输入 100、国内分配 60，需求账保留 40 未满足。若目标升至 200 而分配不变，未满足变为 140，线路宽度保持原档。容量模型可以进一步限制那 60 单，结果不回写一期地图。

## 海陆几何与图例

- 运行州句柄、州定义和派生地图 ID 分开。以本局加载的定义、省份、铁路、港口和样条为准。改图即使保留 key 也要复核几何与资源覆盖顺序。多州共享地区时不得硬编码 ID 对照表。
- [海路](../native/src/native_sea_geography.h)与[国内路网](../native/src/native_domestic_model.h)复用原版连接。按行进方向拼接原始样条，保留转折、河流沿岸路径与接缝。港口单端可定向时只画已知片段，完整、部分、缺失分开。禁止借用其他港口或以直线补段。
- 已铺铁路汇总两端都属于当前市场的已建原版连接 `type == 4` 物理区段（在内部流量图模型中映射为边类型 `type == 1`，区别于模型内部表示港内接驳的 `type == 4`），含州内段。沿二维折线去重累计，单位 MU。地图上已有铁路样条不代表铁路已建成。
- [线宽](../native/src/flow_width.h)按正的区段商品数量分档。在 10、50、200、500、2,000、5,000、20,000 处进入下一档，相对宽度依次为 0.5、0.75、1、1.5、2、3、4、6。零不画，未知量不填零。宽度值不代表屏幕像素。
- 市场热度以完整市场最大区段数量为基准，在 20%、40%、60%、80% 处分绿、浅绿、黄、橙、红五档。悬停保持参考尺度。州视图输入绿、输出橙。净流向决定箭头，双向等量时不画单向标记。单商品用稳定商品 ID 配色，原生绿模式不表示热度。

## 线程、缓存与生命周期

渲染回调禁止扫描州或建筑、运行分配与 Dijkstra、等待模拟锁或执行界面脚本效果。界面提交小型命令并读取复制后的结果。后台结果携带世界、修订号和请求代数，接收、计算及提交时检查是否过期。

| 缓存 | 应失效的变化 | 应复用的情况 |
|---|---|---|
| 路由 | 世界、图连通性、建成状态、费用或通行规则 | 仅排序、显示或隐藏 |
| 视图聚合 | 经济快照、分配、作用域、商品及筛选条件 | 同版本同一选择 |
| 原生几何 | 世界或设备代数、精确点序、构造样式、宽度或颜色档 | 同档货量变化、重开同一视图 |

原生池总上限 8,192，当前与待提交条目必须受保护。只复用兼容类型，失败不逐帧重试。输入合并目标为静止约 100 ms、最长等待 250 ms，关闭或释放所有者要立即取消。冷构建每逻辑帧最多 16 次，软预算 2 ms，多个 pass 共用预算。关闭不等于释放所有缓存。换世界先取消旧任务，设备重建另行处理。详见[验收标准与性能采样](BENCHMARKING.md)。
