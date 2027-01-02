# 《物流改写》经济系统深度完善路线图（v2+）

**简体中文** | [English](en/ECONOMY_ROADMAP_V2.md) · [现行经济设计](ECONOMY_DESIGN.md) · [国内货运提案](ECONOMY_PROPOSAL.md) · [引擎约束](ENGINE_RE_NOTES.md) · [当前状态](STATUS.md)

本文档定义《物流改写》（*Victoria 3 Logistics System*）基于已完成 **V3ModFramework（V3MF v0.6.0+ / PR #39–#40）** 与 Victoria 3 `1.15.3` 基线的**经济系统 v2+ 深度完善演进蓝图、数学求解规格、跨模块仓储契约与实机准入门槛**。本文不取代[现行经济设计](ECONOMY_DESIGN.md)（第一版 `v1.4` 规范），而是作为第一版向第二版平滑演进的唯一架构总纲。

---

## 1. 范围、证据口径与不可逾越的红线

### 1.1 四类证据口径边界

为杜绝将未验证设想或离线模型包装为实机已落地能力，本文全程严格区分四类口径：

| 口径分类 | 含义 | 本路线图中的对应对象 |
|---|---|---|
| **已核实源码 / 实测事实** | 已在仓库当前代码或实机记录（如 R304/R309/R310/R312）中实证确认 | 第一版写入点、3B 限额、命令线程耗时、V3MF 五大服务 ABI 与权限约束 |
| **离线 C++20 数学原型** | 已冻结数学规格并通过独立离线单测验证，但**未接入实机写回** | `` `native/src/economy_v2_model.h` ``、`` `native/test/test_economy_v2_model.cpp` `` |
| **工程设计决策** | 已通过多轮红蓝对抗拍板的分期路线、接口字段与配置隔离边界 | 四阶段路线、Stage 3 七项 Gate、Mode A/Mode B 仓储契约、`economy_v2_*` 前缀 |
| **待逆向引擎缺口** | 尚未在 `1.15.3` 实机逆向闭合；验证前**永久冻结对应写路径** | 第 3.3 节列出的 4 项 `1.15.3` 引擎写入前置（含全旁路价格缓存核验） |

### 1.2 不可逾越的工程红线

1. **零破坏第一版默认单机经济写入行为**：
   - 第一版默认单机开启 `economy_beta=1`、`economy_settle=1`，其 6 项 `economy_*` 配置键（`economy_beta`、`economy_settle`、`economy_k1`、`economy_c_trans`、`economy_impact_min`、`economy_max_la_step`）与 `native/src/native_economy_write.h` 的写入/恢复逻辑**在本期零改动**。
   - 新增 v2 配置统一使用 `economy_v2_*` 前缀并独立解析，绝不写入 `native/src/native_economy_write.h`，以免破坏文档与第一版键表的一致性校验。
2. **100% 保留独立过渡版兼容**：
   - 所有依赖 V3MF 服务（`v3mf.task.v1`、`v3mf.panel.v1` 等）的能力在独立过渡版或缺少对应宿主插件时均必须自动降级为单线程/原生 ImGui，且单线程与多线程数学结果必须**位级一致**。
3. **联机严格 fail-closed（0 OOS 底线）**：
   - 继续强制叠加宿主 `v3perf.session.v1::is_singleplayer()` 与本地双位内存校验（`0x05C9D578` 8-bit `mp_role == 0` **且** `0x05C9D6D0` 32-bit `GameIsMultiplayer == 0`，叠加 `phase == 4`、`machineFlag == 0` 与世界句柄校验）。
   - 任一校验失败、版本偏移不可证（如 `1.15.1` 缺失双位偏移）或过渡态双位不一致时一律立即拒写并撤销会话状态。
4. **第二版成交价严格冻结**：
   - 在第 3.2 节全部 **7 项 Stage 3 硬准入 Gate** 与第 3.3 节 **4 项待逆向引擎前置** 实机验通前，第二版独立成交价、动态运价与影子账本**绝对禁止写回游戏引擎**。

---

## 2. 第一版现状实证诊断（Victoria 3 `1.15.3` 基线）

基于仓库 `native/src/` 源码核对与[实测结果](RESULTS.md)（R299/R304/R309/R310/R312），第一版已成功建立受控双写闭环，但存在以下 5 类已证实的结构性短板，构成 v2 演进的直接动因：

### 2.1 方案 3B 成本归因断裂与激励钝化

- 第一版写点 2（`kRvaStateRebuildOrders = 0x00DAD050` → `kRvaGoodsCounterAdd = 0x0148ACC0`）仅向 `smd+0x258`（`CState+0x270`）与 `smd+0x68`（`CState+0x80`）叠加全州 `transportation` 额外买单，不碰 `+0x170`（`vanillaBuy`）。
- **结构缺口**：该机制没有真实货主（建筑/居民/政府）扣款归因，也没有跨州/跨国承运人的定向入账；公路、马车、内河与沿海航运均无独立承运主体。
- **激励钝化**：写入前安全保护要求额外买单价值严格低于全州建筑销售额的 **2%**（`1e5` 定点校验 `50 * buyQtyFixed * transPriceFixed < buildingSalesFixed * 100000`），且本地 `transportation` 价格达到 **`>= £51`（`5100000` fixed，基价 `£30` 的 `+70%`）** 或触及 2% 顶时直接停发 P1 端点买单、仅保留受限 P2 过境买单。这虽防止了铁路通胀失控，但也显著削弱了高运载需求下扩建铁路的盈利反馈。

### 2.2 全州单标量价格杠杆与无货州 `0.75` 锚点正偏置

- 第一版写点 1（`kRvaStateUpdateAccessAndImpact = 0x00DACDD0`）仅通过 `std::atomic_ref<int64_t>` 覆写 `CState+0x60`（全州单一价格影响标量），无法按商品重量/体积、货源地距离或内外贸属性差异化定价；生产期国内 MCMF（`freight.cpp`）中所有商品的 `weight` 与 `freightPerOrder` 仍恒为 `1.0`，尚未接通物理属性表。
- **实证偏置（R304）**：当某州无可运货物（`H <= 1e-12`）时，`rawLa` 取 `1.0`，叠加 `delta = beta * (LA - 0.75)` 后产生 `+0.25` 附加修正，导致 R304 实测样本中 **187 个无可运货物的州里有 186 个价格权重高于原版**。该问题在第一版已冻结基线内不可静默改写，须通过实验开关或 v2 隔离解决。

### 2.3 未核实跨海估算占比过高与环网非单调性

- **73.2% 未核实海运估算（R304）**：同市场未配供需经沿海端口按比例估算海运，占 R304 实测全承运量的 **73.2%（35,942.76 单）**。此类流缺乏逐对原生航线证实与独立承运主体，绝不可在 v2 中直接开账收费，否则会用零成本虚构路径挤出真实铁路。
- **环网非单调现象（R304）**：`RunProgressiveBottleneck`（`logistics_capacity.h`）配合单次 `RerouteTransit` 虽已验证顺序无关与五因缺口守恒，但在 R304 的 **145 次单州扩容测试中仍出现 2 次本州收发量略降**，体现出 `P1 > P2` 非凸词典序在带环路网中的局部 Braess 效应。

### 2.4 现行只读影子求解器（`domestic_shadow_economy.h`）的 4 大数学隐患

1. **州 ID 升序贪心偏袒**：按 `marketStates[market]`（州 ID 升序）串行寻路并扣减 `stateRemCap`/`legRemCap`/`remainingExport`，导致低 ID 州系统性优先抢占廉价铁路与低价产地，高 ID 州被迫走高价替代或断货。
2. **产地报价未扣除下游无效需求**：将全连通分量 `operatingDemand` 直接摊回产地计算 `originPriceFixed`，未剔除被下游通道瓶颈或预算彻底阻断的不可达需求，极端拥堵时会虚假推高产地报价。
3. **安全库存诱发牛鞭效应**：`targetStock = stockTargetWeeks * localUseTarget`（`stockTargetWeeks = 2`）直接挂钩单周瞬时消费，战时征兵或切换生产方式时极易放大为剧烈补库抢运潮。
4. **国际出口超本地可用量硬钳位**：当原版世界市场虚拟池出口量超过本地现货可用量时，只能强行钳位 `effectiveIntlDelta` 维持质量守恒，暴露出原版国际池与现货库存池缺乏清晰分层结算契约。

### 2.5 工程断层、命令线程同步阻塞与 S/L 持久化缺口

- **两处“已写好但未接线”的断层**：
  1. `PublishShadowValuation` 在生产代码中**零调用点**（`v3mf_plugin.cpp` 已注册 `freight.shadow_valuation.v1`，但外部 `acquire_latest()` 当前恒得 `nullptr`），且其 4 槽 `.bss` 池 `4096` 项硬顶在游戏后期（`>500 州 × 50 商品`）必然溢出截断；
  2. `ParseShadowEconomyConfig`（`freight_goods_profile.h`）在 `overlay.cpp` 中**零调用点**，运行期全程锁死硬编码默认物理参数。
- **一版开关与二版影子强耦合**：`EnqueueShadowWeek` 仅在一版 `active == true`（`economyBeta > 0 || economySettle`）时触发，关闭一版写入时会同步调用 `ResetShadowWeeks()`，当前无法单独运行纯只读的二版影子观测。
- **命令线程同步阻塞（R310 / R309）**：在模拟命令线程 `kRvaAccessScopeEnd`（`0x036AF950`）内同步执行 `CopyNativeSnapshot` 与 `RefreshEconomyWritePlan`，R310 实测单次总耗时中位数 **312.5 ms/周**（采集 **169.5 ms** + 计划 **132.4 ms**），5 速下达 **281–391 ms/周**（最高 391 ms），120 天（约 17.14 周）累计停顿约 **5.4–6.7 秒**，直接威胁 [基准测试规范](BENCHMARKING.md) A25 的 120 天五速模拟降幅 `<= 5.0%` 红线。
- **跨存档 S/L 基线丢失**：一版 `NativeEconomyClock` 的 `previousLa` 与 `previousShares` 仅驻留内存（读档或重启即丢失阻尼基线）；二版 `ShadowSession` 因缺少引擎原生战役 ID，目前仅在显式设置 `V3_FREIGHT_SHADOW_CAMPAIGN` 环境变量时才落盘且只绑定进程首个世界，无法自动隔离多槽 S/L。

---

## 3. 四阶段演进路线与 Stage 3 切换硬门控

### 3.1 四阶段渐进路线（零破坏第一版）

| 阶段 | 代号 | 核心交付与行为边界 | 对第一版影响 |
|---|---|---|---|
| **Stage 0** | **V1-Hardening** | 将只读影子管线与一版写开关解耦；接线 `ParseShadowEconomyConfig` 与 `PublishShadowValuation`（诊断只读）；拆分低频静态拓扑缓存与每周动态数值快照，将同步命令线程压至 `<= 25–35 ms/周`；一版无货州 `0.75` 偏置修正**仅可作为默认关闭的实验门控**，不静默改变已验收基线。 | **零改动默认写行为** |
| **Stage 1** | **V2-Shadow（离线内核）** | 交付纯标准 C++20 整型定点演化内核（`` `native/src/economy_v2_model.h` ``）与 14 类离线单测（`` `native/test/test_economy_v2_model.cpp` ``），覆盖 BSP 并行水注、三层海陆国际耦合、防蛛网阻尼与仓储 Mode B 联合守恒。 | **纯离线，零游戏写入** |
| **Stage 2** | **V2-Hybrid / Advisory** | 在单机运行期与第一版同输入并排只读运行 v2 内核；经 `freight.shadow_valuation.v1`（诊断）与无截断 `v2`（全图 RCU）输出到账本对照面板与 V3 Performance `invest_eval_fast` 只读对比；同步推进 4 项待逆向引擎入口实机验证。 | **纯只读并跑，一版继续主控** |
| **Stage 3** | **V2-Live（显式切换）** | 仅在全部 **7 项硬准入 Gate** 与 **4 项待逆向入口** 实机全绿后，经显式配置开关启用；按 `(market, good)` 执行全有或全无硬互斥接管。 | **显式开关切换，可原子回滚** |

### 3.2 Stage 3 七项硬准入 Gate（全部达标前永久冻结）

1. **第一版收口达标**：第一版阶段 1–4 验收项与 A01–A27 全部通过，基线无遗留阻断项。
2. **4 项待逆向 `1.15.3` 引擎写入前置全实机验通**（见第 3.3 节），且每处写点均具备失败不留脏状态与停写原子回滚能力。
3. **跨速与 S/L 位级确定性**：1 速 / 3 速 / 5 速、运行中切速、暂停与读档重跑后，同周 `planDigest` 与核心账本逐位一致。
4. **10 年（520 周）全局宏观收益与反例验收**：按基期价折算的实际人均增加值与人均消费高于原版与第一版基线，低收入阶层生活水平（SoL）与四类典型地区（核心工业区、内陆原料州、沿海枢纽、孤岛/殖民州）无持续恶化，且极端反例测试全部通过。
5. **A25 性能硬线达标**：正式 Present 帧间隔 **P95 增量 `<= 2.0 ms`**（6 窗 × `>= 65 s`），120 天五速模拟速度降幅 **`<= 5.0%`**（含与 V3 Performance 同跑联验）。
6. **大修 Mod 零回归**：与 GORA `1.4.9` 及主流新增商品/建筑/地图类工坊大修 Mod 共存零崩溃、零面板污染、零静默截断。
7. **联机 0 OOS 实测证明**：联机模式下 fail-closed 零写入、零 RNG 消耗，120 天联机实测零 `4:Counters` / `Pops` 失步。

### 3.3 四项待逆向 `1.15.3` 引擎写入前置（诚实边界）

> **明确边界**：以下 4 项均属于**尚未完成实机逆向验证的引擎能力**。在实机逐项提取签名、验证布局并通过回滚单测前，Stage 3 实写**永久保持冻结**，严禁靠猜测偏移硬上。

| 编号 | 待逆向 `1.15.3` 引擎入口 | 必验内容与旁路核查要求 |
|---|---|---|
| **RE-1** | 逐州×逐商品隔离定价写入口（静态起点 `0xDAECF0` / `0xDAEE50` → `CState+0x9E8`） | 不仅要验证隔离覆写单品本地价的安全钩子，还必须**逐一实机核验原版建筑收支结算、居民消费购买力计算、世界市场/贸易中心套利估价与 AI 建设预测是否存在绕过 `0xDAECF0`/`0xDAEE50` 直读旧本地价缓存（`CState+0x9E8` 或独立副本）的旁路路径**；任一旁路未闭合前绝不放行。 |
| **RE-2** | 建筑现金池 / 居民 / 政府扣款与承运建筑定向入账原子入口 | 验证货主真实扣款与承运建筑（铁路/港口）真实入账在同一结算边界内原子闭合，确保零货币凭空增发或湮灭，且支持停写后无残留回退。 |
| **RE-3** | 原版 AI（`0xC8CED0` / `0xC8DA50`）与 V3 Performance `invest_eval_fast`（`0x0c86710`）单一成本源对接 | 验证两者共同读取同一已提交无截断快照（`freight.shadow_valuation.v2`），含运费到手投入价、扣运费出厂净价与铁路扩建边际运力节省额口径一致，且**估价路径 0 副作用、0 RNG 消耗**。 |
| **RE-4** | `CStateMarketData` 卖单侧附加分表偏移 | 用于支持仓储系统 Mode A 双向安全注单（与买单侧 `smd+0x258` 对称，不污染原生基础卖量）。在卖单侧附加分表偏移实机核验前，严禁单边注入虚假买单制造宏观风口。 |

### 3.4 Stage 3 防双重扣费硬互斥规则

Stage 3 对每个 `(market, good)` 执行**全有或全无 + 硬互斥**准入：

1. **未核实路径拒接管**：凡包含未核实海运估算（R304 中 73.2% 桶）或缺少核实承运人的 `(market, good)` 组，拒绝进入 Stage 3 实写，维持只读审计或一版回退。
2. **四项原子同步防双重扣费**：正式接管的 `(market, good)` 组必须同时完成：
   - 旁路原生 MAPI 混价公式（不再让 `state_market_access_price_impact` 重复折价）；
   - 停写第一版方案 3B 对应货流的 `transportation` 额外买单（市场内全部商品切换后通过 CAS 恢复 `CState+0x60`）；
   - 严禁与仓储 Mode A 虚拟注单叠加（价格平抑在 Mode A 双向注单与 Mode B 公式 `S_eff / D_eff` 间**严格二选一**）；
   - 生产停产上限严格取 `effectiveOutputCap = min(vanillaCap, availRatio)`，绝不相乘叠加双重减产。

---

## 4. 第二版核心数学模型与 BSP 并行水注规格

本节定义离线 C++20 内核 `` `native/src/economy_v2_model.h` `` 的精确数学规格。所有核心状态与账本均采用**纯整型定点算术**，彻底消除跨编译器/跨 CPU 指令集（如 FMA 差异）引发的浮点舍入漂移。

### 4.1 定点刻度、128-bit 溢出防护与商品物理定义

- **统一全局刻度**：
  - 数量、容量、货重/货体占位：`*Milli`（`kQuantityScale = 1000`，即 1 游戏订单 = `1000 milli`）。
  - 价格、金额、费率、份额、权重、接入度：`*Fixed`（`kFixedScale = 100000`，即 `£1.00` 或 `100%` = `100000 fixed`）。
  - 语义主键：全局按 `(stateId, goodKey)` 索引（禁止依赖易随 Mod 加载顺序漂移的原始 `goodId`）。
- **Portable 128-bit 算术与溢出 fail-closed**：
  - 严禁使用裸 `__int128`（保障 MSVC 兼容）；在 `econ_v2_detail` 内部封装**有符号与无符号** 128-bit 辅助函数（`WideMulDivFloorI64`、`WideMulDivCeilI64`、`WideMulDivRoundI64`、`CheckedAddI64`、`CheckedSubI64`、`CheckedMulI64`），Clang/GCC 下经 `#if defined(__SIZEOF_INT128__)` 使用 `__extension__ __int128`，MSVC 下使用纯标准 64-bit 分解或 `<intrin.h>`。
  - 任意中间计算或累计值越出 `int64_t` 合法范围时，立即 fail-closed 返回 **`EconomyV2Status::Overflow`**，严禁静默回绕。
- **商品定义与单品方式载重系数 `k_m(g)`**：
  - `EconomyV2GoodDef` 排除 `localOnly || !tradeable || fixedPrice` 商品；战略层权重 `strategicTierMultiplierFixed` 默认为：军工 / 主粮（`Military`/`Staple`）`125000`（`1.25x`）、工业原料（`Industrial`）`110000`（`1.10x`）、一般品（`General`）`100000`（`1.00x`）、奢侈品（`Luxury`）`85000`（`0.85x`）。
  - 运输方式 $m$ 下商品 $g$ 的单位载重占位系数（milli）：

```text
k_m(g) = max(100, ceil(weightMilli(g) * 1000 / stdWeightMilli(m)),
                  ceil(volumeMilli(g) * 1000 / stdVolumeMilli(m)))
```

### 4.2 州容量体系与高价应急马车保底池（`C_cart_floor`）

对任意州 $s$，常规容量延续第一版净基建去重原则：

```text
nonRailNetInfraMilli(s) = max(0, grossInfraMilli(s) - railInfraMilli(s) - infraUsageMilli(s))
C_base(s)               = MulDivFloor(nonRailNetInfraMilli(s), k1Fixed, 100000)
C_rail(s)               = MulDivFloor(spareRailTransSellMilli(s), 100000, cTransFixed)
C_total(s)              = C_base(s) + C_rail(s)
C_sea(s)                = 0                                                      (无海侧资格 nullopt 或 100% 封锁 *seaAccess == 0)
                        = MulDivFloor(MulDivFloor(C_total(s), clamp(*seaAccess, seaAccessMin, 100000), 100000),
                                      merchantMarineFactorFixed, 100000)         (其余沿海州)
```

- **解决 0 铁路满基建 / 战时铁路瘫痪自锁逃生机制（`C_cart_floor`）**：
  - 当 1836 无铁路内陆州工业化导致 `nonRailNetInfra == 0 && C_rail == 0`，或战时铁路缺工停摆时，常规容量归零会造成修路建材与救急粮食彻底运不进的真空死锁。
  - v2 模型在常规容量之外增设严格分池的**高价应急畜力/马车保底池**：

```text
C_cart_floor(s) = clamp(cartFloorMinMilli + MulDivFloor(alphaCartFixed, max(0, grossInfraMilli(s)), 100000),
                        cartFloorMinMilli, cartFloorMaxMilli)
```

  - 默认参数：`cartFloorMinMilli = 20000`（20 单位）、`alphaCartFixed = 50000`（`0.5`）、`cartFloorMaxMilli = 120000`（120 单位）。
  - **严格分池与高价惩罚**：`C_cart_floor` 仅在常规 `C_base + C_rail` 耗尽后启用；单位距离费率强制为 `emergencyCartRate = max(3.5 * railBaseRate, 2.0 * roadUnitRate)`，标记 `operatorKnown = false, simulatedOnly = true`，其运费严格计入无主承运人分项 `unattributedCarrierFeeFixed`，**绝不挂账给 0 级铁路建筑**，形成清晰高价信号倒逼玩家与 AI 扩建铁路，绝不低价抢占铁路货流。

### 4.3 多商品共享 `Cap_outbound_reachable(s, g)` 与三重抗蛛网阻尼

1. **多商品共享外运物理容量紧约束（杜绝 N 倍虚高）**：
   本州可用外运总物理容量池同时受「本州剩余总容量」与「所有可用出边容量之和」双重钳位：

```text
C_out_pool(s) = min(max(0, C_total(s) + C_cart_floor(s) - C_intl_used(s)),
                    sum_{e in out(s)} C_edge_avail(e))
```

   当孤岛遭遇 100% 封锁且无陆路出边时，$\sum C_{\text{edge,avail}} = 0 \implies C_{\text{out\_pool}}(s) = 0$，产地不会因虚假外部需求推高本地价。
   按各商品在最小载重系数 $k_{\min}(g)$ 下的原始外运容量需求 `reqCap(s, g) = ceil(D_ext_raw(s, g) * k_min(g) / 1000)` 汇总 `ReqSum(s) = sum_g reqCap(s, g)` 后按比例切分：

```text
Cap_out_cap(s, g)            = reqCap(s, g)                                       (若 ReqSum(s) <= C_out_pool(s))
                             = floor(reqCap(s, g) * C_out_pool(s) / ReqSum(s))    (否则)
Cap_outbound_reachable(s, g) = floor(Cap_out_cap(s, g) * 1000 / k_min(g))
```

   恒满足 $\sum_g \lfloor \text{Cap\_outbound\_reachable}(s, g) \cdot k_{\min}(g) / 1000 \rfloor \le C_{\text{out\_pool}}(s)$。

2. **三重显式抗蛛网稳定器（诚实定界非收缩映射）**：
   - 产地有效外销需求先经 **50% EMA 平滑**（$\lambda = 50\%$），再经 `Cap_outbound_reachable(s, g)` 截断；
   - 按 Victoria 3 `1.15.3` 75% 价格区间（`[0.25 * basePrice, 1.75 * basePrice]`，完全独立于 MAPI/原版接入度）求目标产地价，再施加**周步幅阻尼** `maxOriginPriceStepFixed = 10000`（`±10% * basePrice / 周`，可配置）；
   - 动态 C 买方运费分摊份额施加 **50% 阻尼**：`a_t = round((a_{t-1} + D / (D + S)) / 2)`，且仅采用撮合前跨州运营缺口 `D` 与可外运余量 `S`（剔除仓储常规补库与 `mixed` 国际分量）。
   - **数学诚实声明**：带多周在途时滞与硬预算约束的非线性动态价格系统**不构成严格的全局压缩/收缩映射**；因此本文不作无依据的理论收缩宣称，而通过离线单测 #11（52 周 + 2–4 周在途时滞 + 紧双边预算 + 50% 需求阶跃）实证振幅衰减收敛、无 `0.25 <-> 1.75` 极限环振荡。

### 4.4 有界边际价值、全连续 Lipschitz 加权水注与 BSP 两段式并行（`K_max = 6`）

1. **有界支付意愿与替代门槛（彻底消灭无备选发散）**：
   消费州 $d$ 对商品 $g$ 的有限最高支付意愿上限 `W_max(d, g)`：若买方给定显式 `maxBuyerLandedPerUnitFixed` 则取之，否则取 `MulDivFloor(strategicTierMultiplierFixed(g), MulDivFloor(175000, basePriceFixed(g), 100000), 100000)`。
   有界替代门槛价 $P_{\text{alt}}(d, g) = \min(W_{\max}(d, g), P_{\text{second\_best}}(d, g))$（孤岛无陆路备选时直接取 $W_{\max}(d, g)$），路线 $r$ 的单位运力边际价值被钳制于 $[0, V_{\text{cap}}]$：

```text
v(r) = clamp(floor(max(0, P_alt(d, g) - (P_origin(s, g) + f_r)) * 1000 / k_r), 0, V_cap)
```

   （其中 $k_r \ge 100$ 防除零）。孤岛奢侈品不再因为无备选路而得到 $\infty$ 优先级，绝不会抢光救急粮食的港口配额。

2. **优先级硬分层与全连续加权对称比例水注（消除 `1e-5` 断崖、零虚拟拥堵费）**：
   - 硬分层：**Tier 0（国际原版 `statePairs` 实占端口） > Tier 1（国内运营缺口） > Tier 2（国内跨州常规补库）**；同州内 **P1（端点收发） > P2（纯过境）**。
   - 同一优先级桶内彻底废弃按 $v(r)$ 硬排序截断，改为 Lipschitz 连续正竞争权重（`1e5` 定点，默认 `W_base = 100000` [1.0 保底]、`W_bonus = 200000` [至多 +2.0 增益]、`V_ref = 3000000` [£30]）：

```text
w_i = MulDivFloor(reqCap_i, W_base + clamp(MulDivFloor(v_i, 100000, V_ref), 0, W_bonus), 100000)
```

   - 对超载资源 $C_{\text{rem}}$ 执行有限步精确整数水注：求水位 $\lambda$ 满足 $\sum_i \min(\text{reqCap}_i, \lfloor \lambda w_i \rfloor) \le C_{\text{rem}}$，饱和流锁死为 $\text{reqCap}_i$，未饱和流按 $w_i$ 比例分摊，整型尾差按**最大余数法 + 规范键 `(marketId, goodKey, srcStateId, dstStateId, routeHash)`** 确定性分配。
   - 严守 **Q9（零虚拟拥堵费）**：竞争权重仅决定紧缺容量的分配比例，实际成交运费恒等于真实路段单价与装卸费之和。

3. **BSP（Bulk Synchronous Parallel）两段式有界迭代（`K_max = 6` 轮）与多资源顺序无关提交**：
   - **Phase A（无锁只读并行，可由 `v3mf.task.v1` 按 `(market, good)` 分片执行）**：所有 worker 仅读取当轮冻结的 `ReadOnlyCapView`（各州剩余总/海/保底容量、各边余量、产地余量、产地价与运价），各自独立运行选路（易腐品最多保留 `<= 8` 个非支配 `(cost, weeks)` 标签）、预算初检与连续权重计算，输出 `IntentBatch(market, good)`，**零共享写入、零锁争用**。
   - **Phase B（同步屏障 + 顺序无关多资源联立水注）**：主线程汇齐所有 `IntentBatch` 后，**严禁按任意遍历顺序串行扣减共享资源**；而是对每个受限共享资源（产地剩余供给、各边容量、州 `C_sea`、州 `C_total`、州 `C_cart_floor`、买卖双边共享预算）**各自独立求解连续加权水注帽 `alloc_res(i)`**，随后对每条竞争流取沿线全部资源帽的 **`min`**，按规范键 `(marketId, goodKey, srcStateId, dstStateId, routeHash)` 确定性提交成交批次并扣减剩余资源，未满足残余进入第 $r+1$ 轮重寻次优路径。
   - **数学保证**：0 资源超支、100% 输入置换不变（任意打乱州 ID / 边 / 商品顺序结果完全一致）、1 线程顺序执行与 4 线程真并发执行产出的全账本与 `planDigest` **严格 0-bit 差异**。

### 4.5 分方式动态运价、反拆单舍入与复式资金守恒

- **分方式运价与公路动态下界（防铁路死亡螺旋）**：
  - **Rail**：按两端 `localTransPriceFixed` 均值与 `cTransFixed` / `distRef` 计价；当 `operatorBuildingHandle != 0` 时标记 `operatorKnown = true`；
  - **Road**：强制锚定动态下界 `roadUnitRate(e) = max(roadBaseRate, MulDivRound(roadPremiumRatioFixed, railRefRate(e), 100000))`（默认 `roadPremiumRatioFixed = 160000` [`1.60x`]，配置硬钳制 `>= 125000` [`1.25x`]），即便铁路 `transportation` 涨至 `+75%` 封顶仍保证公路严贵于铁路，彻底阻断货流逃离铁路的死亡螺旋；
  - **EmergencyCart**：`max(3.5 * railBaseRate, 2.0 * roadUnitRate)`，`operatorKnown = false`；
  - **River / VerifiedCoastal**：按对应基率与海侧封锁/商船因子计算。
- **反小额拆分舍入套利与微单门槛**：
  - 设置最小独立成批门槛 `kMinLotQuantityMilli = 10`（避免 `1 milli` 灰尘单造成 `goodsFixed == 0` 空转；低于门槛残余留归本州未满足或余量账本，保 0 误差质量守恒）。
  - 凡正货量、正距离、正费率的合法批次，单段运费采用 **`WideMulDivCeilI64` 保底 `>= 1 fixed`（`1e-5 £`）**，多段尾差按稳定 `(edgeId, legIdx)` 用最大余数法分配，确保将 1000 单拆为 100 笔 10 单时总运费**不降反升或等价**。
- **复式资金守恒（含归属分项，0 误差）**：
  - 严格区分有核实经营者的铁路/港口运费 `attributedCarrierRevenueFixed` 与无主方式（Road / `C_cart_floor` / 无主水运）运费 `unattributedCarrierFeeFixed`，每笔批次及全市场汇总恒满足：

```text
buyerPaidFixed - sellerReceivedFixed
  == buyerFeeFixed + sellerFeeFixed
  == sum(leg.feeFixed + leg.handlingFeeFixed)
  == attributedCarrierRevenueFixed + unattributedCarrierFeeFixed
```

- **环网非凸 `P1 > P2` 局部 Braess 边界声明**：在一般带环多商品网络中，由物理优先级 `P1 > P2` 产生的非凸约束天然无法在所有任意拓扑下排除局部 Braess 异常；模型通过输出 `monotonicityAnomalyCount` 持续暴露与监测异常，绝不虚报全局凸单调性。

---

## 5. 国内货运 × 跨海海运 × 世界贸易三层耦合

为彻底消除第一版「跨海估算 73.2% 与国际贸易口径割裂」的问题，v2 采用三层显式物理耦合模型：

| 层级 | 范围与数据源 | 容量扣减与优先级 | 计价、动态 C 与 Stage 3 边界 |
|---|---|---|---|
| **Layer 1：国际贸易与商船耦合** | 原版 `CState+0x898` 国际 `statePairs`（`EconomyV2IntlPair1e5`） | **Tier 0 最高物理优先级**；以 `1e5` 精度经 `PairRemainder ∈ [0, 99]` 跨周无损折算为 `milli`，扣减沿海起终州 `C_sea` 与 `C_total`，并受 `merchantMarineFactorFixed` 动态商船运力缩放 | `mixed` 国际混合分量不更新国内动态 C 买方份额；跨周余数精确纳入质量守恒 |
| **Layer 2：已核国内沿海航线 vs 隔离未核估算桶** | ① 已核实国内沿海航线（`VerifiedCoastal`）；② 同市场未配供需比例估算海运 | ① 按 Tier 1/2 参与 BSP 水注，受 `seaAccessFixed`（100% 封锁 `== 0` 断航）与 `merchantMarineFactorFixed` 约束；② **严格隔离至 `unverifiedSeaEstimatedMilli`** | ① 正常计费；② **强制 `simulatedOnly = true`，零收费、不与铁路竞货、不进动态 C、禁止进入 Stage 3 实写** |
| **Layer 3：国内陆路与内河网络** | Rail / Road / River / 耗尽常规后的 `EmergencyCart` | 按 Tier 1（国内运营）> Tier 2（跨州补库）及 P1 > P2 经 BSP 连续加权水注分配，各商品按 `k_m(g)` 占容 | 参与产地报价、动态 C 份额、真实运费结算与复式资金归属 |

全市场按 `(market, good)` 满足三层联合质量守恒恒等式（`conservationErrorMilli == 0`）：

```text
Delta(inTransit) + Delta(warehouseStock)
  == produced + intlIn_eff - intlOut_eff - actualUsed - storageLoss - transitLoss
```

（其中 `intlIn_eff`、`intlOut_eff` 计入 `1e5` 国际余数 `PairRemainder` 跨周结转，杜绝浮点折算丢尾。）

---

## 6. 已完成 V3ModFramework（V3MF v0.6.0+ / PR #39–#40）安全边界与防幻觉矩阵

以下矩阵逐项核对自已完成上游框架源码（`c4b329e`），明确经济 v2 可安全借力的服务、能力门控、线程边界及**绝对不存在的功能**：

| V3MF 服务 | 真实前提与能力门控 | 线程 / 生命周期边界 | 经济 v2 安全应用边界与降级策略 |
|---|---|---|---|
| **`v3mf.task.v1`** | **0 额外 capability**，宿主默认常驻 | 懒启线程池（`clamp(cores/2, 1, 4)` 线程，队列 256 / 记录 512）；全回调 SEH 隔离；`v3mf_task_shutdown_nonblocking()` 防 `RtlExitUserProcess` 死锁；后台严禁读引擎内存 | **核心推荐**：承担经济 v2 BSP Phase A 按 `(market, good)` 分片无锁并行求解；主线程在 `N+1` 边界 `wait_task` 确定性归约。独立版退回单线程，与多线程 `planDigest` **0-bit 差异**。 |
| **`v3mf.panel.v1`** | 非宿主内置，由可选 `v3mf-overlay`（`gfx`）提供；消费者需经 `v3mf_panel_get(api)` 并具备 **`V3MF_CAP_GUI`**（复用 5 项能力 `hook,gfx,config,content,gui` + `optional_dependencies: ["v3mf-overlay"]`） | 56B ABI；纯 ASCII 2 参 `poll`；在 `V3MF_EVENT_PLUGINS_LOADED` 延迟绑定，由主线程 `on_frame` 驱动；每插件限 4 面板 × 64 行（`<=127B` 文本），隐藏态零开销；`Ctrl+F8` 切换不撞 `VK_INSERT` | **可选只读诊断浮窗**：展示经济 v2 影子对账、守恒误差、瓶颈州与双口径 LA 摘要。独立版、缺少 `v3mf-overlay` 或未授 `gui` 时 **100% 静默降级至现有 ImGui**，零核心强依赖。 |
| **`v3mf.objects.v1`** & **`v3mf.data.v1`** | 需 `framework.ini` **`[data] enabled=1`（默认关）** + `V3MF_CAP_DATA`（`open_panel` 另需 `V3MF_CAP_GUI`）；仅 `1.15.3` 单机双位通过可用 | **仅主线程**且须在宿主 `object_enter` 回调窗内（严禁在命令线程/工作线程调用）；仅 7 类对象（**不含 Goods / TradeRoute / Spline**）；返回本地化 UTF-8 文本；单次引擎 SEH 异常即永久熔断本进程服务 | **严禁用于 1,156 州 × 54 商品全图周扫**；仅可选用于低频诊断单州/单建筑核验与诊断面板「一键跳转瓶颈州/市场」（`open_panel`）。 |
| **`v3mf.script.v1`** | 需 **`[script] enabled=1`（默认关）** + `V3MF_CAP_SCRIPT`；仅 `1.15.3` 单机可用 | **仅主线程**；进入时抢占全局 RNG 锁（`0x5439e60+16`）与槽，模拟忙时返 `V3MF_EBUSY`；单次异常永久停用 | **绝不作经济核心依赖**；仅可在严格可选降级下注册 `v3mf_freight_*` 只读 Trigger 供工坊事件查询 LA 与缺口。 |
| **`v3mf.memory.v1`** | **0 额外 capability**，停用 `v3_memory` 仍可用 | 动态解析 `K32GetProcessMemoryInfo` / `psapi.dll`，线程安全只读 | 可选接入性能/诊断面板监控经济缓存与工作区内存占用。 |
| **`freight.shadow_valuation.v1` → `v2`** | 插件自发布只读共享服务（配合 `v3perf.{session,gui,game}.v1` 与 `v3mf.lifecycle.v1`） | **`v1`** 为 4 槽 × **4096 项硬顶** `.bss` 池，超限必置 `kShadowValFlagTruncated`；**`v2`** 规划为无截断动态全图 RCU 双缓冲 | **`v1` 严格仅限 Stage 0–2 诊断与小范围对照**；升级至无截断 **`v2`** 是 Stage 3 解禁原版 AI 与 V3 Performance `invest_eval_fast` 投资估价的硬前提，防止第 4097+ 条目回退原版 MAPI 造成同市场分裂估值。 |

> **防幻觉红线声明 — V3MF 绝对不存在以下 3 类能力**：
> 1. **不存在**向 `.v3` 存档注入或读写自定义二进制段落的 API；
> 2. **不存在**定向改写建筑现金池、国库余额或单州单品成交价的通用 ABI；
> 3. **不存在**跨联机客户端的状态同步或握手校验通道。

---

## 7. 与仓储系统（战区 C）的跨模块 Mode A / Mode B 逐字段契约

经济 v2（战区 B）与仓储系统（战区 C，详纲见 `` `docs/WAREHOUSE_DESIGN.md` `` 与 `` `docs/en/WAREHOUSE_DESIGN.md` ``）遵循**零互相 `#include`、纯值传递 POD、唯一真源分离**原则：

- **唯一真源（SSOT）划分**：
  - **仓储模块**独占实物库存（`stockMilli`）、库容/周转约束、腐损策略、防串档旁路持久化与反套利规则；
  - **经济 v2** 独占全网流量分配、运价结算与在途队列（含跨州补库在途剩余量 **`inTransitInboundIntakeMilli`**）。
- **双模式架构**：
  - **Mode A（独立 / 第一版过渡）**：由 `` `native/src/warehouse_model.h` `` 独立运行，仅依赖 `seaAccessFixed`、`coverageWeeksFixed` 及原版基础买卖单（`+0x170` / `+0x1D0`）；实机注单须待 RE-4 卖单侧附加分表偏移验证后方可启用双向限幅注单。
  - **Mode B（与经济 v2 两阶段握手耦合）**：采用与战区 C 逐字母锁定的双 POD 结构（全线 `*Milli = 1e3`、`*Fixed = 1e5`，语义键 `(stateId, goodKey)`）：

### 7.1 Mode B 逐字段锁定结构体

**Phase 1（仓储 → 经济 v2）：`WarehouseWeekIntent`**

| 字段名 | 类型 | 语义与防双重计账边界 |
|---|---|---|
| `stateId` | `uint32_t` | 目标州 ID |
| `goodKey` | `std::string` | 商品稳定语义键（免疫 Mod 加载顺序重排） |
| `availStockAfterDecayMilli` | `int64_t` | 本周先扣仓储腐损后的可支配库存（milli） |
| `decayMilli` | `int64_t` | 本周仓储腐损量（供联合质量守恒核对） |
| `maxLocalReleaseMilli` | `int64_t` | 本地直放上限：**0 运费、0 货款、0 跨州运力**（严禁对自有库存重复付费） |
| `maxExportReleaseMilli` | `int64_t` | 产地仓经市场跨州外放上限：走真实跨州运费与结算账本 |
| `maxLocalSurplusIntakeMilli` | `int64_t` | 仅吸纳本州当周真实盈余的本地入库上限（0 跨州运力） |
| `maxCrossStateIntakeMilli` | `int64_t` | 跨州补库请求上限：经济 v2 **Tier 2 低优先级**，且**严禁计入动态 C 分母 `D`** |
| `maxIntakeLandedPriceFixed` | `int64_t` | 补库最高可接受含运费到手价上限（`1e5`） |
| `minReleasePriceFixed` | `int64_t` | 放仓最低价格触发门槛（`1e5`） |
| `intakeBudgetFixed` | `int64_t` | 本周可支配补库现金预算上限（`1e5`） |
| `emergencyRelease` | `bool` | 战时/封锁应急放仓标志 |
| `emergencyStrategicIntake` | `bool` | 战时战略囤货标志（受可售余量 15% 硬顶且仍走真实预算与运费） |

**Phase 2（经济 v2 → 仓储）：`WarehouseWeekCommit` + 在途真源回传**

| 字段名 | 类型 | 语义与防泄漏契约 |
|---|---|---|
| `stateId` | `uint32_t` | 目标州 ID |
| `goodKey` | `std::string` | 商品稳定语义键 |
| `actualLocalReleaseMilli` | `int64_t` | 实际本地直放量（直接抵扣本州净缺口，0 运费 0 货款） |
| `actualExportReleaseMilli` | `int64_t` | 实际跨州外放成交量（走真实运费结算） |
| `actualLocalSurplusIntakeMilli` | `int64_t` | 实际本州盈余入库量 |
| `actualCrossStateArrivedIntakeMilli` | `int64_t` | **本周在途到期并扣除途中损耗后实际抵达入仓量**（绝不提前在发运周记入库存） |
| `actualCrossStateShippedIntakeMilli` | `int64_t` | 本周新发运进入经济在途队列的跨州补库量 |
| `actualCrossStateTransitLossMilli` | `int64_t` | 本周跨州补库在途途损量（**封死仓储在途抵扣因途损永久泄漏**） |
| `weightedIntakeCostFixed` | `int64_t` | 本周实际入库加权含运费到货成本（`1e5`） |

经济 v2 同步按 `(stateId, goodKey)` 向仓储下一周 Phase 1 回传当前真实在途补库剩余量 **`inTransitInboundIntakeMilli`**，严格保持跨周在途恒等式：

```text
inTransitInbound_next == inTransitInbound
                       + actualCrossStateShippedIntakeMilli
                       - actualCrossStateArrivedIntakeMilli
                       - actualCrossStateTransitLossMilli
```

### 7.2 六步单周耦合时序、双口径 LA 与联合守恒证明

1. **Step 1（仓储先腐损与意图申报）**：仓储结合经济 v2 回传的 `inTransitInboundIntakeMilli` 扣除在途占用，先结算本周 `decayMilli`，输出 `WarehouseWeekIntent`。
2. **Step 2（本地直放与本州盈余先抵消）**：若本州存在运营净缺口，先以 `actualLocalReleaseMilli <= maxLocalReleaseMilli` 本地直放冲抵（0 运费、0 货款、0 跨州运力，彻底堵死自有库存重复付账与低买高卖刷钱）；若本州存在真实盈余，在满足本地运营后允许按 `actualLocalSurplusIntakeMilli` 本地入库。
3. **Step 3（跨州补库降级 Tier 2 与外放并网）**：`maxExportReleaseMilli` 作为产地外运供给并入市场走真实运费；`maxCrossStateIntakeMilli` 严格降为 **Tier 2**（全市场 Tier 1 运营全部出清后才分配剩余余量与余容）且**不计入动态 C 分母 `D`**。
4. **Step 4（经济 v2 BSP 出清与到期交割）**：经济 v2 结算在途到期批次（扣途损后得 `actualCrossStateArrivedIntakeMilli`）、新发运跨州补库 `actualCrossStateShippedIntakeMilli` 与在途途损 `actualCrossStateTransitLossMilli`，回写 `WarehouseWeekCommit`。
5. **Step 5（双口径 LA 与价格平抑二选一互斥）**：
   - **`rawTransportLaFixed`**：纯物理运输满足率，**绝不把仓储放仓算作运力满足**，防止短期放仓掩盖真实铁路缺口、误导玩家与 AI 停止修路；
   - **`effectiveSupplySecurityFixed`**：计入仓储放仓后的实际供货保障率，用于驱动生产上限 `outputCap = min(vanillaCap, availAfterWh / requiredInput)`；
   - **价格平抑互斥**：Mode A 注单与 Mode B 公式 `S_eff = S_op + whRelease` / `D_eff = D_op + whIntake` **严格二选一**，禁止同时叠加造成双重平抑。
6. **Step 6（全域零误差联合质量守恒代数证明）**：
   - 仓储侧：$\Delta \text{whStock} = \text{localIntake} + \text{crossArrived} - \text{localRelease} - \text{exportRelease} - \text{whDecay}$；
   - 经济在途侧：$\Delta \text{econInTransit} = \text{domesticShipped} + \text{crossShipped} - \text{domesticArrived} - \text{crossArrived} - \text{econTransitLoss}$；
   - 全市场供需平衡：$\text{produced} + \text{intlIn\_eff} - \text{intlOut\_eff} + \text{localRelease} + \text{exportRelease} + \text{domesticArrived} = \text{actualUsed} + \text{localIntake} + \text{domesticShipped} + \text{crossShipped}$；
   - 将三式相加，`localRelease`、`exportRelease`、`localIntake`、`crossArrived`、`crossShipped`、`domesticShipped`、`domesticArrived` 全部精确两两抵消，得到 0 误差联合守恒恒等式：

```text
Delta(whStock + econInTransit)
  == produced + intlIn_eff - intlOut_eff - actualUsed - whDecay - econTransitLoss
```

---

## 8. 性能预算、AI、GORA 兼容、联机 0 OOS 与离线验证清单

### 8.1 120 天五速性能预算拆解（对标 A25）

| 阶段 / 线程 | 现行第一版实测（R310） | v2 目标预算 | 关键工程手段 |
|---|---|---|---|
| **静态 / 低频拓扑更新** | 每周随 `CopyNativeSnapshot` 重复解码 | **`< 2 ms`**（仅世界/铁路/港口变化时刷新） | 拆分 `SplineNetwork`/`SeaGeography` 静动态视图，缓存 CSR 邻接表 |
| **命令线程同步动态采集** | **169.5 ms**（加计划共 **312.5 ms**，5 速 **344–391 ms**） | **`<= 25–35 ms/周`** | 命令边界仅拷贝本周动态订单/运力紧凑数组，严禁在命令线程同步跑完整 v2 求解器 |
| **两拍异步求解（`v3mf.task.v1`）** | 后台单线程红黑树 `std::map` 频繁堆分配 | 单核 `<= 45 ms`；**2–4 核并行 `<= 15 ms`** | 扁平稠密数组 + CSR 边表 + 预分配工作区零热路径 `malloc`；BSP Phase A 按 `(market, good)` 并行 |
| **`N+1` 周期边界提交** | — | **`< 2 ms`** | 在 `N+1` 边界调用 `wait_task` 确定性等待完成后原子切换，**绝不因现实时间超时跳周或回退旧计划**（保 1/3/5 速位级一致） |
| **整机目标（A25）** | 尚未通过 A25 | Present P95 增量 **`<= 2.0 ms`**；120 天五速降幅 **`<= 5.0%`** | 消除命令线程长阻塞与渲染帧冷构建毛刺 |

### 8.2 AI 适应性与 V3 Performance 联调

- Stage 0–2 期间，原版 AI 与 V3 Performance 的 `invest_eval_fast`（`0x0c86710`）继续共享第一版写入的 `CState+0x60` 与 `transportation` 买单，天然口径一致；
- Stage 3 切换前必须通过无截断 **`freight.shadow_valuation.v2`** 将含运费到手投入价、扣运费出厂净价与铁路扩建边际运力收益同时接入原版 AI（`0xC8CED0`/`0xC8DA50`）与 `invest_eval_fast`，全程 0 副作用、0 RNG 消耗；并持续以 `rawTransportLaFixed` 反映真实物理缺口，避免仓储短期放仓诱使 AI 停建铁路。

### 8.3 GORA `1.4.9` 与工坊大修 Mod 共存约束

- **消除 128 商品硬上限**：v2 模型层按动态 `goodKey` 与向量索引建表，不依赖 2×64-bit 位掩码硬顶；未知工坊商品自动安全回退默认物理参数（`k = 1.0`、`loss = 0`、`General` 战略层）。
- **可配置建筑运力键表**：铁路与港口运力来源支持按配置建筑键列表识别，而非仅硬编码单一 `building_railway`。
- **零覆写原版文件与配置隔离**：不覆写原版 MAPI `base_values` 与静态修正文件；v2 新配置统一采用 `economy_v2_*` 前缀，独立于 `native/src/native_economy_write.h` 的 6 项一版键。

### 8.4 联机 0 OOS 边界与远期准入

- **现行与 v2 早期**：严格保持单机双位（`0x05C9D578` + `0x05C9D6D0`）+ `v3perf.session.v1` fail-closed；联机时拒写所有引擎缓存与订单、不调 `v3mf.{data,objects,script}.v1`、零 RNG 消耗。
- **远期联机同步准入门槛（未全部实测达标前严禁声明 `V3MF_FLAG_MULTIPLAYER_SAFE`）**：全定点整型零浮点漂移与位级 `planDigest` 仅是必要前提，仍必须补齐**跨客户端参数与伴生状态摘要同步校验机制**，并通过真实双机 120 天 + 热加入（Hotjoin）+ 重同步（Resync）零 `4:Counters` / `Pops` 失步实测。

### 8.5 离线 C++20 原型 14 类强制单测验收矩阵

离线原型 `` `native/src/economy_v2_model.h` `` 与 `` `native/test/test_economy_v2_model.cpp` ``（纯标准 C++20、零 `<windows.h>`、零裸 `__int128`，须同时 0 警告通过 Zig Clang `-std=c++20 -O2 -Wall -Wextra -Werror` 与 MSVC 2022 `/std:c++20 /permissive- /EHsc /W4 /WX`，兼容 `1.15.3` / `1.15.1`）必须全部覆盖以下 14 类强制验证：

| # | 强制测试类别 | 核心断言 |
|---|---|---|
| 1 | **全市场物料质量守恒** | 含 `1e5` 国际 `PairRemainder`（`[0, 99]`）跨周结转、库损与途损，`conservationErrorMilli == 0` |
| 2 | **复式资金守恒（含归属分项）** | 每笔与全市场 `buyerPaid - sellerReceived == buyerFee + sellerFee == sum(legFees) == attributed + unattributed`（误差 `== 0`） |
| 3 | **置换不变性（消除州 ID 偏袒）** | 多组随机打乱州 ID / 边 / 商品输入顺序，交付量、分州成本与 `planDigest` 严格 0-bit 差异 |
| 4 | **有界边际价值 + 连续水注抗断崖** | 孤岛无备选奢侈品不抢光救急粮港口；`v_i` 微扰 `1e-5` 分配量连续平滑，无 `100% -> 0%` 跳变 |
| 5 | **真多线程 BSP 位级一致性** | `std::thread` 4 路并发执行 Phase A 对比单线程顺序执行，全账本与 `planDigest` **0-bit 差异** |
| 6 | **反拆单舍入套利 + 微单门槛** | 1000 单拆为 100 笔 10 单总运费不降反升或等价（`ceil >= 1 fixed`）；`< kMinLotQuantityMilli (10)` 灰尘单不空转且质量守恒 0 误差 |
| 7 | **`C_cart_floor` 破局 + 公路动态下界** | 0 铁路满基建内陆州经 `C_cart_floor` 打破死锁且归入 `unattributedCarrierFeeFixed`；铁路 `+75%` 涨价时公路仍 `>= 1.60x`（硬底 `>= 1.25x`）防死亡螺旋 |
| 8 | **三层耦合与未核海运隔离** | 国际 `statePairs` Tier 0 扣海侧与 `merchant_marine`；已核国内海路正常结算；未核海运估算严格隔离 `simulatedOnly` 零收费零污染动态 C |
| 9 | **MAPI 正交性与停产上限去重** | 原版 MAPI `0%–100%` 变化下已接管交易结果位级一致；生产上限为 `min(vanillaCap, availRatio)` |
| 10 | **多商品共享 `Cap_outbound_reachable`** | 拥堵与孤岛全封锁时产地有效需求严格受出边与总容量紧钳位，不虚高 N 倍 |
| 11 | **52 周时滞紧预算蛛网衰减** | 2–4 周在途时滞 + 紧双边预算 + 50% 需求阶跃下，三重阻尼使价格与货流振幅衰减收敛，无 `0.25 <-> 1.75` 极限环 |
| 12 | **跨战区 Mode B 仓储联合守恒与防泄漏** | 按 `WarehouseWeekIntent` / `WarehouseWeekCommit` 实测本地直放 0 运费 0 货款、产地外放走真实运费、跨州补库 Tier 2 不进动态 C、多周在途补库含 `actualCrossStateTransitLossMilli` 0 泄漏、双口径 `rawTransportLaFixed` vs `effectiveSupplySecurityFixed`、联合质量守恒 `== 0` |
| 13 | **极端冲击与 128-bit 溢出保护** | 大清亿级人口极值（`5e8 milli * 5e7 fixed`）128-bit 零回绕 + 故意超 `INT64_MAX` 触发 `EconomyV2Status::Overflow` fail-closed + 全海运封锁切换陆路放仓 + 战争运力腰斩 |
| 14 | **520 周长期稳态与规模微基准** | 10 年（520 周）稳态无资金漂移/负库存 + 200 州 × 20 商品毫秒级性能基线与重复运行 `planDigest` 位级一致 |

> **验证边界诚实声明**：上述 14 类离线 C++20 单测仅证明经济 v2 数学内核、并行确定性、溢出安全与跨战区仓储接口守恒；**不代表实机引擎接入或 Stage 3 实写已验通**。所有涉及 `1.15.3` 实机写入、120 天五速 A25 帧率与双机联机 0 OOS 的结论，均必须以真机实测与第 3.2–3.3 节全部门控放行为准。
