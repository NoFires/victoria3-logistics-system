# 仓储系统可行性与架构设计（v3 冻结规格）

**简体中文** | [English](en/WAREHOUSE_DESIGN.md) · [首页](../README.md) · [总计划](MASTER_PLAN.md) · [架构与货流](ARCHITECTURE.md) · [经济设计](ECONOMY_DESIGN.md) · [经济提案](ECONOMY_PROPOSAL.md) · [引擎适配](ENGINE_RE_NOTES.md) · [当前状态](STATUS.md)

> **文档状态与证据边界（Victoria 3 `1.15.3` + V3ModFramework `v0.6.0+` / `c4b329e` 基线）**
>
> - **规格版本**：本文档为战区 C 经多轮红队对抗与架构预审后冻结的 **v3 完整可行性白皮书**，与离线确定性 C++20 引擎 `native/src/warehouse_model.h`、多分支伴生持久化 `native/src/warehouse_persistence.h` 及 15 类单测 `native/test/test_warehouse_model.cpp` 逐字段对齐，并与经济系统路线图 `docs/ECONOMY_ROADMAP_V2.md` 锁定跨模块双模式 POD 契约。
> - **已落地范围（阶段 0）**：本轮仅交付独立离线 C++20 定点模型、防串档伴生持久化层、离线回归单测与本双语设计文档；**零改动**第一版默认单机经济写入（`economy_beta=1`、`economy_settle=1`）、独立过渡版（`version.dll` + `freight/freight.dll`）与联机双位 fail-closed 保护。
> - **明确未验证 / 待逆向项**：截至 `1.15.3` 基线，仓库**尚未逆向验证** `CStateMarketData` 卖单侧附加分表偏移、**无**已验证的国库或建筑现金池写偏移、**无** `.v3` 存档序列化读写钩子、亦**无**跨进程稳定战役 ID 与 `.v3` 文件名导出接口。实机双侧注单（阶段 2）与 100% 复式货币中性（阶段 3）均受对应硬前置门禁冻结，绝不跳过验证提前写回游戏内存。

---

## 1. 业务定位与核心痛点

原版 Victoria 3 采用纯流量（flow-only）周结算：本周未消费的供给立即消散，本周缺口立即转化为价格暴涨与投入品短缺惩戒，不存在跨周实体商品蓄水池。叠加物流运力上限、海运封锁与跨周在途运输后，会放大以下四类玩法与经济痛点：

1. **战争封锁与断海运缓冲**：海外殖民州、岛屿要塞（如新加坡、马耳他、直布罗陀）或本土孤岛在战时 `seaAccessFixed -> 0` 时，若无本地战略库存，开战首周即会因断航触发高额短缺惩戒与军工停摆。仓储的目标是通过战前有界备货提供 **2–8 周** 的物理生存缓冲窗。
2. **军工与关键战略物资跨周备货**：和平期未动员时 `small_arms`、`artillery`、`ammunition` 等军工品需求极低；一旦全面动员，单周消耗数倍跃升。仓储允许在和平期温和吸纳军工品与 `grain`、`coal`、`iron`、`steel` 等基础战略物资，并在战时按需有序放仓，削平动员潮汐。
3. **征兵与战损致运力腰斩的产线过渡窗**：战时铁路缺工、港口受损或临时改线会导致州总运力与海运运力骤降；本地现货库存为工业与民生赢得调整生产方式和扩建运力的缓冲时间。
4. **商贸与建设周期削峰填谷**：对周期性供给过剩或短缺，在严格宽迟滞带外做有限幅度吸纳与释出，平抑短时极端尖峰价格，同时绝不扭曲长期供需均衡。

### 1.1 非目标与红线边界

- **不做“国库套利印钞机”**：在无国库/建筑现金池写偏移前，严禁把低买高卖差价注入国库或制造无成本永动补贴。
- **不修改 `.v3` 存档与原版游戏文件**：严禁写入原版 `.v3` 存档，严禁覆写原版或 GORA `1.4.9` 游戏文件。
- **不破坏独立过渡版与联机 0 OOS**：仓储数学引擎与持久化层必须 100% 脱离 V3MF 独立可运行；联机或单机身份无法核验时严格 fail-closed 拒写。
- **不污染既有第一版经济配额**：仓储配置键必须使用独立 `warehouse_*` 前缀，严禁塞入 [native/src/native_economy_write.h](../native/src/native_economy_write.h) 或复用 `economy_*` 键，亦不得侵占第一版方案 3B 的 `< 2%` 铁路运力买单额度。

---

## 2. 全定点物理与经济数学模型

为保证跨编译器（MSYS2 UCRT64 GCC、MSVC 2022、便携 Zig Clang）与跨速/跨会话的**位级确定性**，仓储引擎核心计算全面禁用 `double`/`float`，并禁用裸 `__int128`。

### 2.1 全局定点刻度、可移植 128-bit 算术与自包含物性表

#### 全局刻度常量（与战区 B 经济 v2 全线统一）

| 常量名 | 数值 | 语义与字段命名后缀 |
|---|---:|---|
| `kWarehouseQuantityScale` | `1,000` | 所有数量、库容、占地、吞吐与库存均使用 **`*Milli`**（1 单位订单 = `1,000`） |
| `kWarehouseRateScale` | `100,000` | 所有价格、金额、维护费、比率、权重、海运接入度与覆盖周数均使用 **`*Fixed`**（£1 或 100% = `100,000`） |
| `kWarehouseSpaceScale` | `1,000` | 单品占地系数使用 **`*Milli`**（1.0 标准库容单位 = `1,000`） |

#### 可移植有符号/无符号 128-bit 算术与零外部耦合

- **头文件独立性**：`native/src/warehouse_model.h` 为纯标准 C++20 header-only 实现（命名空间 `v3`），**严禁 `#include "freight_goods_profile.h"`、`freight.h`、Win32 或 V3MF 头文件**（`freight_goods_profile.h` 依赖 `freight.h` 且含 `double` 与耐久品 `0.0` 损耗，不能直接复用）。
- **可移植 128-bit 中间运算（`namespace warehouse_detail`）**：在 `#if defined(__SIZEOF_INT128__)` 下通过 `__extension__ __int128` / `unsigned __int128` 执行中间乘除，在 MSVC 及其他平台上使用纯 C++20 64-bit 分解实现；同时提供**有符号** `MulDivFloorI64`、`MulDivCeilI64`、`MulDivTruncI64` 以及饱和加减乘，确保可为负的 `realEntityCashWindfallFixed` 与 `marketCashWindfallFixed` 在亿级人口与极端大数下零回绕、零 UB。

#### 可囤积判定、自包含 50+ 商品表与占地向上取整

1. **动态排除不可囤积品**：运行时凡满足 `localOnly || !tradeable || fixedPrice`（涵盖 `transportation`、`electricity`、`services`、`merchant_marine`、`gold` 及工坊自定义本地服务），一律判定 `storable = false`；模型全程以稳定字符串 `goodKey` 为键，不写死商品总数或易漂移的引擎 `goodId`。
2. **自包含 50+ 原版商品纯 `int64_t` 定点回退表**：涵盖原版全部可交易与本地商品，按物理属性赋予 `spaceFactorMilli` 与基础周损耗率 `baseStorageLossRateFixed`（`100,000 = 100%`）：

| 商品分类 | 代表商品 `goodKey` | 默认周损耗率 `baseStorageLossRateFixed` | 阶段 2 自动注单政策 |
|---|---|---:|---|
| 高易腐品（生鲜） | `fish` | `5,000`（`5.00%/周`） | **默认硬禁自动买单**（`>= 1,500`） |
| 高易腐品（肉果） | `meat`, `fruit` | `4,000`（`4.00%/周`） | **默认硬禁自动买单**（`>= 1,500`） |
| 中易腐品（食品） | `groceries` | `1,500`（`1.50%/周`） | **默认硬禁自动买单**（`>= 1,500`） |
| 干粮主食 | `grain` | `500`（`0.50%/周`） | 允许受控储备 |
| 经济作物干货 | `sugar`, `tobacco` | `300`（`0.30%/周`） | 允许受控储备 |
| 饮品干货 | `coffee`, `tea` | `200`（`0.20%/周`） | 允许受控储备 |
| 耐久工业/军工/消费品 | `coal`, `iron`, `steel`, `tools`, `small_arms`, `artillery`, `ammunition`, `oil`, `rubber` 等 | `100`（`0.10%/周`，约 `5.07%/年`） | 允许受控储备（可配 `[0, 99999]`） |
| 未知工坊商品（兜底） | 任意未入表可交易非固定价商品 | `spaceFactorMilli = 1,000`, `baseStorageLossRateFixed = 100`（`0.10%/周`） | 允许受控储备（并支持 `warehouse_good_<key>_*` 覆写） |

3. **占地计算严格向上取整**（防止小额数量截断为 0 占地导致绕过库容上限）：

$$\text{spaceMilli}(q_{\text{milli}}, g) = \text{MulDivCeilI64}\big(q_{\text{milli}},\ \text{spaceFactorMilli}(g),\ 1000\big)$$

---

### 2.2 正交去重州库容上限与超容处置

原版基建 `grossInfra` 已包含铁路贡献 `railInfra`。为杜绝铁路重复计入、0 铁路开局死局、大修 Mod 重命名建筑致库容归零、负基建异常以及亿级人口溢出，州库容采用严格防呆与正交拆解公式：

```text
grossNonNeg  = max(0, grossInfraMilli)
railClamped  = clamp(railInfraMilli, 0, grossNonNeg)
nonRailGross = grossNonNeg - railClamped
portClamped  = max(0, portLevel)
depotClamped = max(0, depotLevel)

C_wh_raw(s)  = 4 * nonRailGross
             + 10 * railClamped
             + 80000 * portClamped
             + 250000 * depotClamped        // 单位：milli
C_wh(s)      = min(C_wh_raw(s), 100000000)  // 硬顶 100,000 标准库容单位
```

- **防 0 铁路死局与大修 Mod 韧性**：无铁路内陆州仅凭基础/人口/河流等 `nonRailGross`（如 `3,000 milli` → `12,000 milli` = 12 单位地方粮仓/商栈）即可正常备货；若大修 Mod 替换铁路或港口建筑键导致 `railClamped = 0`，原铁路基建仍保留在 `nonRailGross` 中按 `4×` 托底，永不归零。
- **单品库容占比上限与平滑腾挪**：常态下单一商品最多占用 `35%` 的州总库容；战时军工或玩家显式抬高战略目标时上限可提至 `50%`。**当占比上限动态收紧或向军工倾斜时，严禁强行删除/蒸发已存粮食或其他低优商品**，只冻结低优商品的新入库，通过自然放仓与周腐损平滑腾挪空间。
- **异常采集保护**：当 `grossInfraFallback == true` 时，fail-closed **冻结本州本周全部出入库**，保留既有库存且仅按常规损耗结算，不销毁玩家存货。
- **拆港/拆铁路缩容处置（防拆建退款套利）**：当 `occupiedSpaceMilli > C_wh(s)` 时，立即置州级状态 `overflowEvacuation = true`，**绝不折现退款**；对超出库容部分（及超容期间露天堆放风险）施加额外露天腐损 `+5,000`（`+5%/周`），将超容品优先排入受吞吐限幅的出库池，并**锁定全州所有商品新入库，直至 `occupiedSpaceMilli <= C_wh(s)` 且额外冷静 `4` 周**（由州级 `overflowCooldownRemaining` 持久化追踪）。

---

### 2.3 严格质量守恒律、小额保底损与 EMA 战略目标

#### 每周确定性四步状态推进

对每个 `(stateId, goodKey)`，在每个游戏周边界 `t -> t + 1`（`week = hour / 168`）严格按四步执行：

1. **期初腐损（封死小额截断免损漏洞）**：
   设有效损耗率 `effectiveRate = clamp(baseLoss + overflowExtraLoss, 0, 99999)`。当 `stock_t > 0` 且 `effectiveRate > 0` 时，强制**向上取整且保底 `>= 1 milli`**：
   $$\text{decay}_t = \text{clamp}\Big(\text{MulDivCeilI64}(\text{stock}_t,\ \text{effectiveRate},\ 100000),\ 1,\ \text{stock}_t\Big)$$
   由此彻底消除 `< 1,000 milli` 库存因向下取整永久 `0` 损耗的漏洞。
2. **可用期初余量**：`avail_t = stock_t - decay_t`（满足 `0 <= avail_t <= stock_t`）。
3. **同周互斥出入库**：同一州同一商品在同一周严禁同时发生入库与出库（`in_t == 0 || out_t == 0`）。
4. **期末质量守恒强断言**：
   $$\text{stock}_{t+1} = \text{stock}_t + \text{in}_t - \text{out}_t - \text{decay}_t$$
   必须恒满足 `stock_{t+1} >= 0`、`decay_t <= stock_t` 且单品与全图守恒误差 `conservationErrorMilli == (stock_{t+1} - stock_t) - (in_t - out_t - decay_t) == 0`。任何违背即 fail-closed 整周拒交。

#### 每槽持久化状态与 EMA + 军工战略保底

`WarehouseSlotState` 按 `(stateId, goodKey)` 维护并完整落盘：
- `stockMilli`：期末实物库存；
- `emaDemandMilli`：指数移动平均周消耗基线（阻尼系数 `λ = 20%`，首周初始化为 `baseBuy_0`），过滤单周尖峰以消除牛鞭效应；
- `cooldownWeeks`：换向冷静剩余周数；
- `lastDirection`：上次非零操作方向（`None` / `Intake` / `Release`）；
- `uint32_t weeksSinceLastRelease`：连续未发生真实放仓的周数（发生真实放仓即归 `0`，未放仓每周饱和 `+1`；持久化保存以防跨 S/L 丢失 4 周腐损黑洞阻断窗口）；
- `pendingInboundMilli`：Mode B 下用于对账参考的在途补库量；
- `lastTouchedSeq`：单调逻辑序号（零墙钟依赖）。

针对和平期未动员时军工 `baseBuy ≈ 0` 导致开战即空仓的问题，军工品（`category == Military`）采用 **EMA + 战略保底目标**：

$$\text{targetStockMilli} = \max\Big(\text{MulDivFloorI64}(\text{targetWeeksFixed},\ \text{emaDemandMilli},\ 100000),\ \text{strategicFloorMilli}\Big)$$

其中 `strategicFloorMilli` 默认按本州该商品可用单品库容配额的 `15%` 托底（玩家与 AI 均可调），确保和平期仍能温和预置战略弹药与枪炮储备。

---

### 2.4 装卸吞吐上限、双来源可购/有效基数与加权 `w` 纯整型二分限幅

#### 州总周转吞吐与单品限幅

- **全州常规周总吞吐**：每周入库占地 + 出库占地之和不超过 `25% * C_wh(s)`；启用封锁/紧急放仓时，出库侧临时扩容至 `50% * C_wh(s)`。
- **共享吞吐与库容优先级**：应急军工/主粮放仓 > 超容疏散 > 常规高价出库 > 常规低价入库。
- **单品常规周转限幅**：常规每周单品入库或出库不超过其单品目标库容上限的 `50%`。

#### Mode A 精准孤岛封锁权重与 `S_elig` / `D_elig`（救活消费州与产地州）

若单纯用本州 `stateBaseSell` 限制入库、用 `stateBaseBuy` 限制出库，无矿消费州与岛屿要塞（如伦敦、新加坡、马耳他，`stateBaseSell == 0`）将永远无法在和平期备货，纯产矿州（`stateBaseBuy == 0`）在全市场紧缺时也无法向外放仓。v3 显式引入干净的市场级基准 `(marketBaseSellMilli, marketBaseBuyMilli)`、原版混价权重 `priceWeightFixed`（`w ∈ [0, 100000]`）、海运接入度 `seaAccessFixed`（`std::optional<int64_t>`）与陆路连通标志 `bool hasLandConnection = true`：

```text
isolatedByBlockade = (seaAccessFixed.has_value() && *seaAccessFixed == 0 && !hasLandConnection)
wAccFixed          = isolatedByBlockade ? 0 : clamp(priceWeightFixed, 0, 100000)
```

在此基础上定义 Mode A 接入加权的可购供给与有效需求基数：

$$S_{\text{elig}} = S_{\text{state}} + \left\lfloor \frac{w_{\text{acc}} \cdot \max(0,\ S_{\text{mkt}} - S_{\text{state}})}{100000} \right\rfloor,\qquad D_{\text{elig}} = D_{\text{state}} + \left\lfloor \frac{w_{\text{acc}} \cdot \max(0,\ D_{\text{mkt}} - D_{\text{state}})}{100000} \right\rfloor$$

- **和平期消费州/岛屿要塞**：`wAccFixed > 0`，可通过 `S_elig` 在市场充裕时按库容与吞吐有序囤货；
- **战时 100% 封锁海外孤岛**：`seaAccessFixed == 0 && !hasLandConnection` 强制 `wAccFixed = 0`，`S_elig == S_state`、`D_elig == D_state`，彻底杜绝被封锁孤岛跨海虚买，同时不误杀拥有本地产出的被封锁大岛；
- **纯产地州**：全市场高溢价时通过 `D_elig` 顺畅向市场放仓。
- （注：在 **Mode B** 与经济 v2 耦合时，本地自吸严格 `<= max(0, opSurplus)`，消费州跨州备货走经济 v2 Tier 2 低优先级实运并按途损与到期实结入仓，产地州经 `maxExportReleaseMilli` 走真实跨州运力与运费。）

#### 精确加权 `w` 原版 75% 价格曲线与纯整型二分求根

原版 Victoria 3（`0xC8DA50`）单池价格曲线在 `[0.25 P_0, 1.75 P_0]` 区间内满足：当 $S \ge D$ 时 $P(S, D) = P_0 \cdot (1 - 0.75 \cdot \min(1, (S - D) / D))$；当 $D > S$ 时 $P(S, D) = P_0 \cdot (1 + 0.75 \cdot \min(1, (D - S) / S))$（$S=0$ 或 $D=0$ 时直达上下限边界）。本地混合价为：

$$P_{\text{local}}(\Delta) = \text{MulDivFloorI64}\big(w,\ P_{\text{mkt}}(\Delta),\ 100000\big) + \text{MulDivFloorI64}\big(100000 - w,\ P_{\text{state}}(\Delta),\ 100000\big)$$

由于 $P_{\text{local}}$ 对入库买单增量 $\Delta B$ 单调非降、对出库卖单增量 $\Delta S$ 单调非增，引擎放弃存在拐点误差的近似反解，直接在 $[0, \Delta_{\max}]$ 上执行**确定性纯整型二分求根**（`SolvePriceBoundedBuyDeltaMilli` / `SolvePriceBoundedSellDeltaMilli`，至多 `30` 步、单次 `< 150 ns`），精确求得不推穿入库上限 $P_{\text{buy\_max}}$ 或不砸穿出库下限 $P_{\text{sell\_min}}$ 的最大整数 $\Delta^*$，100% 精确兼容任意 $w \in [0, 1]$ 及 `0.25` / `1.75` 饱和拐点。

---

### 2.5 宏观风口诚实论证、3 重腐损黑洞阻断与阶段 2 强制运维

#### 正面承认无财政写偏移下的宏观风口

在 Victoria 3 `1.15.3` 尚未具备国库与建筑现金池安全写偏移之前，单纯在市场注入买单（拉高 $P$）或卖单（压低 $P$）会影响真实实体的净现金流：

$$\Pi_{\text{real}} = (S_{\text{real}} - D_{\text{real}}) \cdot P$$

过剩期（$S_{\text{real}} > D_{\text{real}}$）注买单拉高 $P$、短缺期（$D_{\text{real}} > S_{\text{real}}$）注卖单压低 $P$，两者均会使真实实体的净现金流差额扩大。若不做严格约束，玩家甚至可以借助高腐损品周周满仓补买，构筑“腐损黑洞永动机”持续向本国上游产业发放免费补贴。

为此，v3 对宏观风口实施 **一等双口径强制审计 + 5 重硬封堵**：

1. **双口径宏观风口一等审计指标**（每笔 `WarehouseOrderDelta` 与每周 `WarehouseWeekResult` 强制核算）：
   - 单州真实实体风口：
     $$\text{realEntityCashWindfallFixed} = \text{MulDivTruncI64}\big(S_{\text{state}} - D_{\text{state}},\ P_{\text{local,post}} - P_{\text{local,base}},\ 1000\big)$$
   - 市场级溢出风口（防跨州价格溢出盲区）：
     $$\text{marketCashWindfallFixed} = \text{MulDivTruncI64}\big(S_{\text{mkt}} - D_{\text{mkt}},\ P_{\text{mkt,post}} - P_{\text{mkt,base}},\ 1000\big)$$
   - 扣除运维后的净注入：`netMacroInjectionFixed = realEntityCashWindfallFixed - upkeepCostFixed`，并汇总全图 `totalMarketCashWindfallFixed`。
2. **腐损黑洞 3 重硬阻断器**：
   - **铁律 1 — 高腐损品禁自动注单**：凡 `baseStorageLossRateFixed >= 1500`（`>= 1.5%/周`，覆盖 `fish`、`meat`、`fruit`、`groceries`）在阶段 2 实机注单模式**默认硬禁自动入库**（仅允许阶段 1 影子观测，或留待阶段 3 真实扣款/建筑包模式）。
   - **铁律 2 — 超容疏散禁买冷却锁**：凡库容缩减或缩容到货触发 `overflowEvacuation == true`，全面锁定该州所有商品新入库直至 `occupiedSpaceMilli <= maxCapacityMilli` 且额外冷静 **`4` 周**，彻底堵死“拆建触发露天腐损→补买刷补贴”。
   - **铁律 3 — 80% 滞后补仓 + 禁周周补腐死循环**：对任意 `(state, good)`，若 `stock >= 80% * targetStock` 且近 `4` 周无真实放仓（`weeksSinceLastRelease >= 4`），**硬禁止触发纯补自然腐损的买单**；库存自然缓慢衰减至 `< 80% * targetStock` 或进入真正深跌/战备放仓周期后再按限幅补库，绝不机械周周补腐发钱。
3. **全州买单 `< 1.0%` 产值独立硬顶**：阶段 2 全州所有商品仓储买单总值严格 `< 1.0% * stateBuildingSalesFixed`，且与第一版方案 3B 铁路买单（`< 2.0%`）独立分账，零侵占既有铁路运力结算。
4. **阶段 2 强制运维成本闭环（非可选）**：启用阶段 2 实机写回必须二选一绑定真实运维成本：
   - **路径 2A（纯 C++ 通路）**：将占容与周转运维折算为本州 `transportation` 附加买单 `upkeepTransportBuyMilli`，**严格排在第一版 3B 铁路买单之后**（仅使用 3B 剩余的 `< 2.0%` 额度，绝不削减一版 3B 写回；剩余额度耗尽时按比例同步压缩本州非紧急入库吞吐，绝不免费白嫖）；
   - **路径 2B（可选内容包）**：经可选 `building_logistics_warehouse` 由原版财政与雇佣体系真实支付维护费。
5. **定位诚实声明**：阶段 2 实机双侧注单（仍须先逆向验通卖单附加分表）明确作为**单机默认关闭、玩家可选开启的受控战备缓冲**；真正的 100% 复式货币中性将随经济系统路线图 `docs/ECONOMY_ROADMAP_V2.md` 的 Stage 3（真实扣款、承运人入账与独立成交价）合流完成。

---

### 2.6 反无限低买高卖刷钱 7 重铁锁与配置解析规范

1. **断绝国库套利印钞口**：实机不向国库写入任何价差利润；离线财务台账实测在 52 周剧烈震荡价格下，叠加宽死区、维护费、装卸费、腐损与价格反作用后，往复套利净利严格 `<= 0`。
2. **强制宽迟滞死区（Hysteresis Deadband）**：`ParseWarehouseConfig` 硬强制 `sellPriceFloorFixed - buyPriceCeilingFixed >= 15% * P_0`（常规商贸默认 `<= 0.90 P_0` 入库、`>= 1.15 P_0` 出库，死区 25%；战略备战默认 `<= 1.00 P_0` 入库、`>= 1.25 P_0` 出库，死区 25%）；非法缩小死区时 **fail-closed 自动钳制**并告警。
3. **同周互斥 + 换向冷却期**：同周绝不同时入库与出库；方向反转触发 `cooldownWeeks = 2` 周冷静期（仅封锁/应急放仓可豁免“入→出”冷却，绝不豁免“出→入”冷却）。
4. **加权 `w` 纯整型二分限幅**：单周注单永不穿透自身入库上限或出库地板，彻底阻断蛛网震荡。
5. **干净基准防自反馈死循环**：输入基准严禁读取被自身注单污染的总买/卖单（`CState+0x80`/`+0xD0`），必须锚定干净的建筑+人口买单 `CState+0x170` 与建筑卖单 `CState+0x1D0`。
6. **零初值冷启动与拆建不退款**：新开局起始周、新建仓库与超窗/校验失败冷启动一律 `stock = 0`，拆建降容永不折现退款。
7. **严格守恒与全异常 fail-closed**：守恒误差非零、联机状态、单机核验失败或 `grossInfraFallback` 一律阻断写回。

#### 配置键与下周边界草稿提交

- 仓储配置全部使用独立 **`warehouse_*`** 前缀（如 `warehouse_enabled`、`warehouse_mode`、`warehouse_buy_ceiling_pct`、`warehouse_sell_floor_pct`、`warehouse_target_weeks_military`、`warehouse_good_<key>_*` 等），由 `ParseWarehouseConfig` 独立解析，**严禁**写入 [native/src/native_economy_write.h](../native/src/native_economy_write.h) 或复用 `economy_*` 前缀（保障 `tools/check_docs.py` 与既有 `v3mf_config_bridge` 无损保留）。
- **配置草稿延迟生效（`pendingPolicyDraft`）**：来自 UI 面板、热键或配置重载的开关、目标周数与「一键封锁放仓」改动，仅写入 `pendingPolicyDraft`，统一在**下一游戏周边界（`hour / 168` 推进前）**原子冻结生效，确保 1/3/5 速与暂停切速逐周位级一致。

---

## 3. Victoria 3 `1.15.3` 引擎偏移与 V3MF (`c4b329e`) 服务真实边界

所有地址与服务能力均逐行核自 [native/src/offsets.h](../native/src/offsets.h)、[docs/ENGINE_RE_NOTES.md](ENGINE_RE_NOTES.md) 与上游 V3ModFramework `v0.6.0+`（`c4b329e`）真实源码，**严禁假定不存在的钩子或偏移**。

### 3.1 `1.15.3` 引擎内存与钩子边界（已验证 vs 明确待逆向）

| 类别 | 对象 / 入口 | `1.15.3` 偏移 / 状态 | 核验结论与仓储用法边界 |
|---|---|---|---|
| **已验证（只读基准）** | `CState` 数据库与干净供需 | `CStateDb = 0x05C3FA90`；`smd = +0x18`；市场接入 `+0x58`；海运接入 `+0x68`；**干净建筑+人口买单 `+0x170` (`smd+0x158`)**；**干净建筑卖单 `+0x1D0` (`smd+0x1B8`)**；总基建 `+0x1D98`；基建占用 `+0x1DC8` | **已实机验证**；仓储决策必须锚定 `+0x170` / `+0x1D0`，绝不读被注单污染的总买单 `+0x80` 或总卖单 `+0xD0` |
| **已验证（只读拓扑）** | 建筑、国家与商品目录 | `world+0x2DB8`、`bldgDb = 0x05CAC5B8`、`bldgEconDb = 0x05CACD38`、`CountryDb = 0x05C3E220`、`GoodsCatalog` 动态解码 | **已实机验证**；注意 `CGoodsCounter` 2×64-bit 掩码当前读取上限 128 商品，但仓储离线模型与持久化严禁硬编码 128 或 `goodId` |
| **已验证（周期与会话）** | 安全捕获窗与世界销毁 | `kRvaAccessScopeEnd = 0x036AF950`、`kRvaCommandScopeReturn = 0x01098026`、`kRvaDestroyNativeWorld = 0x014C5860`、游戏小时 `machine+0x08`（`week = hour / 168`） | **已实机验证**；`AccessScopeEnd` 仅负责轻量只读快照拷贝，仓储推进必须在独立后台单线程执行，绝不叠加主模拟同步耗时（当前约 `281–391 ms`） |
| **已验证（联机门控）** | 单机双位标志 | `kRvaMpRole = 0x05C9D578`（8-bit）、`kRvaGameIsMultiplayer = 0x05C9D6D0`（32-bit，`1.15.1` 置 `0` 编译期 fail-closed） | **已实机验证**；叠加 `v3perf.session.v1::is_singleplayer()` 执行联机 fail-closed |
| **已验证（买单注入）** | `StateRebuildOrders` + `GoodsCounterAdd` | `0x00DAD050` + `0x0148ACC0` → 写 `smd+0x258`（附加买单表）与 `smd+0x68`（总买单 `CState+0x80`） | **已实机验证**；`GoodsCounterAdd` 接受任意 `goodId`，可供阶段 2 入库买单与 2A 运维买单复用 |
| **明确待逆向（硬阻断）** | **`CStateMarketData` 卖单侧附加分表偏移** | **尚未逆向验证**（仅知只读总卖单 `smd+0xB8` / `CState+0xD0` 与建筑卖单 `smd+0x1B8`） | **硬红线**：未独立逆向并回归验通原版 `StateRebuildOrders` 卖单累加关系前，严禁盲写 `smd+0xB8`，亦**严禁单边上线买单写回** |
| **明确待逆向（硬阻断）** | **国库 / 周收支 / 建筑现金池写偏移** | **仓库内零已验证偏移** | 严禁虚构国库直扣/直入或套利结算；阶段 2 仅走 2A/2B 运维闭环，复式资金归属留待阶段 3 |
| **明确缺失（引擎约束）** | **`.v3` 存档读写钩子 / 战役 ID / 槽位路径** | **不存在 `.v3` 注入钩子**；`V3MF_LifecycleEvent` 与 `V3SessionResetEventV1` 均不提供 `.v3` 路径或跨进程 `campaign_id` | 持久化必须以内容寻址伴生存储（第 4 章）为主底座，严禁依赖修改 `.v3` 或把进程内 `world` 指针当作持久键 |

### 3.2 V3ModFramework (`c4b329e`) 公共服务真实边界

| 服务名 | 真实权限与默认状态 | 线程与调用约束 | 仓储定位与禁区 |
|---|---|---|---|
| `v3perf.session.v1` + `V3MF_EVENT_SESSION_RESET` | 零新权限；`V3TaskQueue` 缺失时宿主 `session_host` 自动兜底 | 主线程事件与无锁原子查询（5 处会话钩子） | **核心会话同步源**（换档/读档/重同步立即清热态；独立版降级用 `kRvaDestroyNativeWorld` + `worldPtr`/`hour`） |
| `v3mf.panel.v1`（[v3mf_panel.h](../native/third_party/v3mf/v3mf_panel.h)） | 需 **`gui` 能力**（与物流插件 5 项能力 `hook,gfx,config,content,gui` 对齐）+ `optional_dependencies: ["v3mf-overlay"]`；ABI `PanelRow=32B`、`PanelEvent=16B`、`Panel=56B` | `v3mf-overlay` 为非早期插件，**必须在 `V3MF_EVENT_PLUGINS_LOADED` 后绑定**（`MAIN_READY` 必得 `NULL`）；**仅主线程宿主回调窗（`on_frame`/`on_event`/`run_on_main`）可调用**，严禁在 DXGI `Present`/`WndProc`/工作线程直调；退出与服务撤销时清句柄且**严禁调 `destroy()`/`off_frame()`**；真实 `poll` 为 **2 参** `poll(panel, &evt)`；每插件限 4 窗×64 行×127 UTF-8 字节、仅 4 种行控件（`TEXT`/`BUTTON`/`CHECKBOX`/`GROUP`），行文案须纯 ASCII | **可选轻量应急速览浮窗**；无滑块/多列表格，不可作唯一主 UI；独立版或未装 `v3mf-overlay` 时静默降级 |
| `v3mf.gui_vars.v1` | `mark_dirty()`/`dirty_epoch()` 零新权限（写 KV 需 `gui`） | 仅维护宿主内存 KV 与脏标记，**不写引擎 `GetVariableSystem`** | 仅作 `v3perf.gui.v1::mark_gui_dirty()` 撤销后的二级兜底 |
| `v3mf.config.v1` | `config` 能力（已有） | 与 `freight.ini` 无损同步 | 仅作全局仓储选项同步增强；`freight.ini` 永远是双轨底座 |
| `v3mf.vfs.v1` | `content` 能力（已有） | 挂载原生 GUI 派生包或远期可选 `building_logistics_warehouse` 内容包 | 保持与本地 `MountData` 降级兼容 |
| `v3mf.task.v1` | **零新权限**，随宿主常驻懒启（`clamp(cores/2, 1, 4)` 线程） | 全回调包 SEH，任务须零引擎调用 | 可选用于阶段 1/3 离线并行计算；单线程顺序与多线程必须位级一致 |
| `v3mf.lifecycle.v1` | `[lifecycle] enabled` **默认关闭（`0`）** | 仅提供 `save_format` 与状态名，无 `.v3` 文件名 | 仅作可选辅助事件，绝不作持久化硬依赖 |
| `v3mf.data.v1` / `v3mf.objects.v1` | `[data] enabled` **默认关闭（`0`）**，需 `data` 能力，仅单机主线程 | `db_chain()` 拒绝括号与参数，**无法读取带参脚本变量**；返回本地化文本且每次抢锁 | **严禁用于全图每周扫描或读回库存变量**；仅可低频只读诊断或 `open_panel` 跳转 |
| `v3mf.script.v1` | `[script] enabled` **默认关闭（`0`）**，需 `script` 能力，仅单机主线程 | 单次文本 `<= 32 KiB`，抢占全局 `SC_RNG` 锁；异常永久熔断 | **彻底禁止作全量仓储持久化**；仅可作远期可选 64-bit 锚点或只读触发器 |

### 3.3 引擎接入路线比选

| 候选路线 | 核心机制 | 优点与缺陷 | 结论 |
|---|---|---|---|
| **主方案：纯 C++ 确定性引擎 → 影子试算 → 双侧限幅注单** | 阶段 0 离线引擎与单测；阶段 1 独立后台单线程只读试算；阶段 2 逆向验通卖单附加分表后双侧成对限幅注单 | 双轨 100% 通用、零覆写原版、兼容大修 Mod、卸载一周随重建归零；缺点为阶段 2 需依赖 2A/2B 运维闭环与风口护栏 | **唯一推荐主方案** |
| **可选增强（路径 2B / 阶段 3）：轻量内容包独立建筑** | 经 `v3mf.vfs.v1` 或常规 Mod 提供可选 `building_logistics_warehouse` 贡献 `depotLevel` 并接入原版雇佣与国库维护 | 天然具备原版财政维护费闭环 | **可选增强，严禁作 V1 硬依赖**（避免冲击大修 Mod 建筑表与独立过渡版） |
| **否决：Modifier 寄生或直改国库/建筑现金池** | 借原版 Modifier 槽存数或强改未验证财政偏移 | 缓存周期覆写、无已验证偏移、极易破坏收支与 AI 估价 | **彻底否决** |

---

## 4. 多分支内容寻址伴生持久化规格

### 4.1 持久化路线比选

| 路线 | 机制 | 双轨支持 | S/L、多槽分叉与防串档能力 | 结论 |
|---|---|---|---|---|
| **路线 1A：多分支内容寻址伴生存储（`WarehouseStateStore`）** | 沿用 [shadow_state_store.h](../native/src/shadow_state_store.h) 的零 `.v3` 写入红线与原子替换，升级为 `(world_key, weekIndex, stateDigest)` 多分支 DAG + 64-bit 文件名校验 | **独立版 + 插件版 100% 通用** | 覆盖单槽推进、周中 S/L 幂等、A/B 多槽来回切档、铁人覆写、切国与 Mod 重排；唯一诚实边界为跨机拷档/超窗无本地记录时 fail-closed 冷启动 | **推荐主方案（必选底座）** |
| **路线 1B：伴生存储 + 可选 64-bit 随档锚点** | 插件版且用户开启 `[script]` 时向 `.v3` 写入单个 64-bit `branch_token` 做极端同构分支消歧 | 仅插件版可选 | 需自定义 `v3mf_` 脚本桥接（`data.c` 禁参不可读） | **远期可选增强（非 V1 依赖）** |
| **路线 2：全量脚本变量寄生** | 每周用 `v3mf.script.v1` 写 3.5 万州×品变量 | 仅插件且默认关 | `SC_RNG` 锁与 32 KiB 限制致严重卡顿、存档膨胀且无法高效读回 | **否决** |
| **路线 3：直接写入 `.v3` 或 Modifier 寄生** | 修改原版 `.v3` 或塞入游戏缓存 | 不可用 | 破坏存档安全、被周期重算覆盖 | **彻底否决** |

### 4.2 路径隔离、零外部链接依赖与双轨迁移边界

- **独立于外部加密/工具库的 header-only 实现**：`native/src/warehouse_persistence.h` 自包含纯 C++20 FIPS 180-4 SHA-256 与 Win32（临时文件 + `_commit` + `MoveFileExW(REPLACE_EXISTING | WRITE_THROUGH)`）/ POSIX 原子写，**零 `bcrypt`/`crypt32`/`util.cpp` 链接依赖**，直接满足 Bucket D 单 TU 编译。
- **严禁写入 `.v3` 存档**：`AtomicWriteFile` 入口硬执行 `EndsWithV3Save` 检查，拒绝任何 `.v3`/`.V3` 目标路径。
- **双轨存储目录**：
  - 独立过渡版：`binaries/freight/state/<world_key>/wh/`
  - V3MF 插件版：`<pluginDir>/state/<world_key>/wh/`
  - 卸载脚本永久保留 `state/` 目录与玩家配置。
- **跨轨迁移诚实边界**：既有 `MigrateLegacyResources` 仅迁移 `freight.ini`、`assets/` 与 `native-gui/`，**不搬运旧版 `binaries/freight/state/`**。玩家从独立过渡版切换至 V3MF 插件版时，持久化加载器按 `ColdStartReason::LegacyUnmigrated` 执行零污染冷启动，绝不跨目录误读陈旧或损坏状态。

### 4.3 世界指纹、高熵无污染 `stateDigest` 与通用起始周

1. **`WarehouseWorldFingerprint` → `ComputeWarehouseWorldKey`**：
   由 `gameBuild`、按 `goodKey` 升序哈希的 `goodsCatalogHash`、地图/州拓扑签名 `stateTopologyHash`、可选手动 `campaignTag`（用于同开局手工隔离）以及显式 **`int64_t startWeekIndex = -1`** 构成（严禁纳入进程内存指针）。
   - **通用起始周防撞档（兼容改年份大修 Mod）**：不写死 `1836`；仅当 `startWeekIndex >= 0 && weekIndex == static_cast<uint64_t>(startWeekIndex)` 时强制触发 `ColdStartReason::FreshStart` 零库存冷启动，既防止同一开局脚本（如 1836）连续开新档时误吃旧档库存，又 100% 兼容任意自定义开局年份的大修 Mod。进入 `week > startWeekIndex` 后，随着全图 700+ 州与 AI 建筑/产消演化，各局 `stateDigest` 自然分叉隔离。
2. **高熵无污染 `ComputeObjectiveStateDigest`（严格白名单 / 污染黑名单）**：
   - **白名单**（`weekIndex` + 按 `stateId` 升序遍历全图每州并经纯 C++20 SHA-256 哈希）：
     `(stateId, ownerCountryId, marketId, totalBuildingLevel, grossInfraQuantized, stateBaseBuyQuantized, stateBaseSellQuantized, popBucket)`。
   - **严格污染黑名单（严禁纳入）**：`CState+0x60`（MAPI 价格影响缓存）、`CState+0x80`（含注单总买单）、`CState+0xD0`（含注单总卖单）、`smd+0x258`（附加买单表）、`CState+0x9E8`（本地价格数组）以及任何进程指针。由此保证开关第一版经济或仓储注单永不污染 `stateDigest`，确保读档稳定命中。

### 4.4 文件命名、免疫漂移编码、分支淘汰与三态幂等 S/L 状态机

#### 文件布局与防碰撞校验

- **检查点文件名**：`wh_w<20d>_<digest16>.chk`（20 位零填充周索引 + 64-bit / 16-hex `stateDigest` 前缀，规避 32-bit 生日碰撞）；文件头与目录索引 `wh_index.dat` 均强制校验完整的 **64-hex `stateDigest` 与 `parentDigest`**。
- **尾部完整性信封**：每个 `.chk` 与 `wh_index.dat` 均附带尾部 `SHA256 <64-hex> <byteLen>` 校验行，任一字节篡改、截断或损坏均立即判定失败并返回 `ColdStartReason::ChecksumCorrupted`。
- **免疫 Mod 重排与切国**：
  - 文件头表记录 `GOOD <localIdx> <goodKey>` 映射，库存行仅引用局部索引并通过稳定字符串 `goodKey` 回绑，彻底免疫工坊 Mod 调整加载顺序导致 `goodId` 漂移串货；
  - 库存主键为 **`(stateId, localGoodIdx)`**（不含 `playerCountryId`），玩家切换国家或观察者视角时仓库实物原地不动，零丢仓、零串仓；
  - 完整持久化全部 `WarehouseSlotState` 字段（**必含 `weeksSinceLastRelease`**）以及州级 `overflowEvacuation` / `overflowCooldownRemaining`。

#### 多分支主链保护淘汰与保留窗口

- **同周分支槽上限**：`kMaxBranchesPerWeek = 4`。同一 `(weekIndex, stateDigest)` 原地刷新；当同周分支槽满需淘汰时，**优先保护被 `wh_index.dat` 中任何晚周记录引作 `parentDigest` 的活跃主链节点**，仅在无子节点的孤立分支中淘汰单调逻辑序号 `lastTouchedSeq` 最小者（零墙钟依赖），确保玩家在 A/B 手动档槽之间反复 S/L 互不覆盖、互不报错拒写。
- **滚动与稀疏保留策略**：保留近期 `32` 周全量检查点 + 每 `13` 周的季度稀疏锚点最多 `16` 个（覆盖约 4 年时间跨度）。季度稀疏锚点仅用于玩家精确回读某历史季度存档本身时命中 `ExactCurrentWeek`/`ExactPrevWeek`，**绝不用于跨多周跳推**。

#### 三态绝对幂等 S/L 加载机（`LoadForWeek`）

| 匹配状态 | 判定条件 | 引擎动作 | 防止的故障 |
|---|---|---|---|
| **`ExactCurrentWeek`** | 命中 `week == currentWeek && stateDigest == currentStateDigest` | 直接恢复该周已结算期末状态与计划，**`advanced = false`，零重复推进、零双倍扣腐损、零重复注单** | 彻底消除周中（如 Week 100 Day 3）反复 S/L 导致单周多次扣腐或双倍发单 |
| **`ExactPrevWeek`** | 命中 `week == currentWeek - 1 && stateDigest == expectedParentDigest` | 以该分支期末状态作为本周初值，正常推进至 `currentWeek` 并以新 `parentDigest` 挂链落盘 | 覆盖正常周推进及跨 1 周 S/L 分叉 |
| **`ColdStart`** | 起始周、未命中分支、跨周间隔 `> 1` 周、校验损坏或旧版未迁 `state/` | 严格 fail-closed **零库存冷启动**，并明确输出 `ColdStartReason`（`FreshStart` / `NoMatchingBranch` / `GapExceedsOneWeek` / `ChecksumCorrupted` / `LegacyUnmigrated`） | 绝不借用未来周、异分支或跨多周跳推的虚假库存 |

- **同进程换档/回主菜单清热态**：插件版订阅 `V3MF_EVENT_SESSION_RESET` 并核验 `v3perf.session.v1::session_gen()`，双轨共同保留 `kRvaDestroyNativeWorld`（`0x014C5860`）与 `worldPtr`/`hour` 倒退检测；任一触发即立即清空内存热态与待执行计划，重新进入三态指纹匹配。

---

## 5. 单机/联机 0 OOS 边界、三层 UI 架构与 AI 零卡顿托管

### 5.1 单机独占与联机 0 OOS（fail-closed）

- **单机双重校验**：所有仓储写回与状态推进门控均严格复核：① 宿主 `v3perf.session.v1::is_singleplayer()`（含 `UINT8_MAX` 未知值 fail-closed）；② 本地 `ValidateEconomySession` 双位校验（`0x05C9D578 == 0 && 0x05C9D6D0 == 0`、`phase == 4`、`machineFlag == 0` 与完整世界句柄，`-Profile 1.15.1` 编译期置 `kRvaGameIsMultiplayer = 0` 自动 fail-closed）。
- **联机零污染**：联机或过渡态标志不一致时，立即撤销仓储写计划、禁止任何内存写入与 `v3mf.{script,data,objects}.v1` 调用、零引擎 RNG 消耗，确保 **0 OOS**。
- **未来联机同步硬门槛（阶段 3+ 远期评估）**：尽管全定点引擎天然保证跨机位级一致的 `stateDigest`/`planDigest`，但必须等到具备跨端配置与状态摘要握手同步机制、并通过真实双机 120 天 + 热加入 + 重同步零失步实测后，方可讨论解锁联机模式。

### 5.2 三层零侵入 UI 架构（兼容原版与 GORA `1.4.9`）

1. **第 1 层 — 原生 GUI 派生展示面（双轨首选主展示面）**：
   沿用 [native/src/native_gui.cpp](../native/src/native_gui.cpp) 的 SHA-256 精确派生包方案（兼容 1.15.3 原版与 GORA `1.4.9` 锚点，保留 `ironroad_state_freight_cell`、`ironroad_state_filters`、`ironroad_market_logistics_content`、`ironroad_flow_legend` 四个必选类型名，绝不覆写游戏原文件），在既有 `ironroad_logistics` 页签内嵌入本州/本市场库容占用、战略品覆盖周数与应急状态摘要；刷新沿用引擎 `GetVariableSystem` + `v3perf.gui.v1::mark_gui_dirty()`（撤销时退回零权限 `v3mf.gui_vars.v1::mark_dirty()` 二级兜底）。
2. **第 2 层 — 可选 `v3mf.panel.v1` 轻量应急浮窗（仅插件版可选增强）**：
   在插件获授 5 项能力（`hook,gfx,config,content,gui`）且宿主已加载可选插件 `v3mf-overlay` 时，于 `V3MF_EVENT_PLUGINS_LOADED` 后绑定 `v3mf.panel.v1`；全部调用严守主线程宿主回调窗（`on_frame`/`on_event`/`run_on_main`），通过真实 2 参 `poll(panel, &evt)` 循环弹出事件；行文案保持纯 ASCII，以预设按钮组（`[Off] [2w] [4w] [8w]` 与 `[Emergency Release]`）和复选框替代无滑块限制；所有变更写入 `pendingPolicyDraft` 并在下周边界生效。独立版、拒授 `gui` 或未装 `v3mf-overlay` 时 100% 静默降级。
3. **第 3 层 — ImGui 覆盖层（`VK_INSERT`）与 `freight.ini`（双轨 100% 永久兜底）**：
   承载高密度逐州×逐品库容表、宏观风口审计、阈值微调与独立 `warehouse_*` 键持久化（可选同步至 `v3mf.config.v1`），在遇到任何未适配第三方 UI 大修 Mod 时仍保证完整控制能力。

### 5.3 AI 零卡顿自动托管（`O(1)` 确定性状态机）

AI 国家托管不做路径搜索与博弈树，采用每 `(state, good)` 常数时间的确定性规则引擎，设计目标为全图 **1,000 州 × 50 商品单周推进耗时 `< 2 ms`**（在独立后台单线程执行，零 `AccessScopeEnd` 同步阻塞，满足 120 天五速预算）：

| 商品类别 | AI 默认目标周数 | 自动入库/出库触发策略 |
|---|---|---|
| 军工战略品（`category == Military` 或战略白名单） | `4` 周（叠加 `15%` 配额战略保底） | `<= 1.00 P_0` 温和备货；本地高溢价（`>= 1.25 P_0`）或海运受阻（`seaAccessFixed < 50000`）自动转入应急放仓 |
| 核心工业品与干粮（`coal`/`iron`/`steel`/`tools`/`sulfur`/`grain`/`oil`/`rubber`） | `2` 周 | `<= 0.90 P_0` 温和吸纳；`>= 1.20 P_0` 有序放仓平抑 |
| 易腐品与奢侈品（`baseStorageLossRateFixed >= 1500` 或 `category == Luxury`） | `0` 周（默认关闭） | 防止腐烂浪费与补贴套利；仅允许玩家按需手动配置 |
| 高压抢占规则 | 动态倾斜 | 战时或高溢价压力下，共享州库容与周转吞吐自动优先保障军工与主粮，暂停非关键品入库（绝不强删既有存货） |

---

## 6. 跨战区 Mode A / Mode B 逐字段 POD 契约、分阶段路线与验证边界

### 6.1 双模式无循环依赖 POD 契约（与战区 B `docs/ECONOMY_ROADMAP_V2.md` 逐字母锁定）

`native/src/warehouse_model.h` 与战区 B `native/src/economy_v2_model.h` **严禁互相 `#include`**，双方通过统一刻度（`*Milli = 1e3`、`*Fixed = 1e5`）与逐字段同构的 POD 契约对接：

- **Mode A（独立 / V1 原版市场模式）**：
  - 入口：`EvaluateWarehouseStandaloneWeek(config, input, prevState) -> WarehouseWeekResult`
  - 使用 `WarehouseStateGoodInput`（含单州与市场干净基准、`priceWeightFixed`、`seaAccessFixed`、`hasLandConnection`、`inTransitInboundIntakeMilli`、`stateBuildingSalesFixed`、`existing3bTransportBuyFixed`、`grossInfraFallback`、`emergencyRelease` 等），输出 `WarehouseOrderDelta` 与汇总 `WarehouseWeekResult`（含 `buyDeltaMilli`、`sellDeltaMilli`、`netReleaseMilli`、`upkeepTransportBuyMilli`、`upkeepCostFixed`、`realEntityCashWindfallFixed`、`marketCashWindfallFixed`、`totalMarketCashWindfallFixed`、`closingStockMilli`、`decayMilli`、`occupiedSpaceMilli`、`coverageWeeksFixed`、`effectiveSupplySecurityFixed` 与 `conservationErrorMilli == 0`）。

- **Mode B（耦合经济 v2 两阶段握手）**：
  - **Phase 1（仓储 → 经济 v2）**：`PrepareCoupledWeekIntent(config, input, prevState) -> WarehouseWeekIntent`（先扣期初腐损，计算净补库缺口与可用库容预留时**直接扣除经济 v2 作为在途 SSOT 提供的 `inTransitInboundIntakeMilli`**，彻底消除跨周途损泄漏与多周重复下单爆仓）。
  - **Phase 2（经济 v2 → 仓储）**：`CommitCoupledWeek(config, intent, commit, prevState) -> WarehouseWeekResult`。

#### 最终锁定 POD 结构体逐字段清单

**`WarehouseWeekIntent`（Phase 1：仓储 → 经济 v2）**

| 字段类型与名称 | 刻度 / 语义 |
|---|---|
| `uint32_t stateId` | 目标州 ID |
| `std::string goodKey` | 稳定商品语义键 |
| `int64_t availStockAfterDecayMilli` | 扣完期初腐损后的可用现货库存（`milli`） |
| `int64_t decayMilli` | 本周期初已扣腐损量（`milli`） |
| `int64_t maxLocalReleaseMilli` | 本州原地直放上限（零运费、不占跨州运力） |
| `int64_t maxExportReleaseMilli` | 产地州可向市场外放上限（走经济 v2 真实跨州运力与运费） |
| `int64_t maxLocalSurplusIntakeMilli` | 本州本地净余自吸上限（严格 `<= max(0, opSurplus)`） |
| `int64_t maxCrossStateIntakeMilli` | 消费州/岛屿要塞跨州补库请求上限（走经济 v2 Tier 2 低优先级实运，**不进入动态 C 分母 `D`**） |
| `int64_t maxIntakeLandedPriceFixed` | 仓储可接受的最高含运费到手入库价（`1e5`） |
| `int64_t minReleasePriceFixed` | 仓储允许出库的最低触发价地板（`1e5`） |
| `int64_t intakeBudgetFixed` | 本槽本周入库预算上限（`1e5`） |
| `bool emergencyRelease` | 是否处于封锁/战时应急放仓态 |
| `bool emergencyStrategicIntake` | 是否启用战略军工紧急备货通道 |

**`WarehouseWeekCommit`（Phase 2：经济 v2 → 仓储）**

| 字段类型与名称 | 刻度 / 语义 |
|---|---|
| `uint32_t stateId` | 目标州 ID |
| `std::string goodKey` | 稳定商品语义键 |
| `int64_t actualLocalReleaseMilli` | 实际本州原地直放量（零运费、零货款） |
| `int64_t actualExportReleaseMilli` | 实际经经济 v2 跨州外放量 |
| `int64_t actualLocalSurplusIntakeMilli` | 实际本州自吸净余入库量 |
| `int64_t actualCrossStateArrivedIntakeMilli` | 本周到期到货的跨州补库量（**无条件全额入仓**） |
| `int64_t actualCrossStateShippedIntakeMilli` | 本周新发运的跨州补库量（仅入经济在途，**绝不提前计入 `closingStock`**） |
| `int64_t actualCrossStateTransitLossMilli` | 经济侧在途补库的本周实发途损量（闭环在途零泄漏对账） |
| `int64_t weightedIntakeCostFixed` | 本周实入货物的加权单位成本（`1e5`） |

#### Mode B 跨战区硬不变式

1. **防超卖约束**：`actualLocalReleaseMilli + actualExportReleaseMilli <= availStockAfterDecayMilli`。
2. **在途途损零泄漏**：经济 v2（在途 SSOT）与仓储双账严格闭合 `inTransitInbound_next == inTransitInbound + shipped - arrived - transitLoss`（0 永久泄漏）。
3. **缩容到货无条件入仓保守恒**：`CommitCoupledWeek` 收到期到货 `actualCrossStateArrivedIntakeMilli` 必须**无条件全额入仓**（严禁按缩水后库容截断丢货），确保跨战区联合守恒误差严格 `== 0`：
   $$\Delta(\text{whStock} + \text{econInTransit}) = \text{produced} + \text{intlIn}_{\text{eff}} - \text{intlOut}_{\text{eff}} - \text{actualUsed} - \text{whDecay} - \text{econTransitLoss}$$
   若到货后令本州 `occupiedSpaceMilli > maxCapacityMilli`，自动激活既有 `overflowEvacuation`（锁全州新入库至清超后额外冷静 `4` 周 + 露天 `+5%/周` 加速损 + 优先疏散），绝不蒸发实物。
4. **双口径物流接入度与价格平抑互斥**：放仓计入 `effectiveSupplySecurityFixed`（反映产线真实抗封锁保障），**严禁把放仓计入 `rawTransportLA`**（防止遮蔽真实铁路运力短缺而误导玩家与 AI 扩建决策）；价格平抑严格二选一互斥（Mode A 引擎注单 vs Mode B 经济 v2 公式 `S_eff/D_eff`，绝不叠加双重平抑）。

---

### 6.2 分阶段演进路线与 CI / 构建接入边界

| 阶段 | 核心交付 | 硬准入与冻结门禁 |
|---|---|---|
| **阶段 0（本轮离线交付）** | `native/src/warehouse_model.h`、`native/src/warehouse_persistence.h`、`native/test/test_warehouse_model.cpp`（规划由单点集成接入 `native/build_tests.ps1` Bucket D）、`docs/WAREHOUSE_DESIGN.md` 与 `docs/en/WAREHOUSE_DESIGN.md` | 双编译器（Zig Clang `-Wall -Wextra -Werror` 与 MSVC `/std:c++20 /permissive- /EHsc /W4 /WX`）在 `1.15.3`/`1.15.1` 下 0 告警全过 15 类单测；`tools/check_docs.py` 全绿；遵循 CI 7 档路径策略（仅改文档走 `docs`，仅改测试走 `core_tests`，改 `native/src/*.h` 自动 fail-closed 走 `all`，严禁放宽 `tools/ci_scope.py`） |
| **阶段 1（实机影子试算）** | 接入与第一版 `economy_*` 开关解耦的独立后台侧车线程，消费只读快照在原生 GUI / ImGui / 可选 `v3mf.panel.v1` 展示全图库容、封锁撑周与拟注单 | 零 `AccessScopeEnd` 同步耗时增量；120 天五速实机验证质量守恒、零震荡与多槽 S/L 零串档 |
| **阶段 2（V1 单机可选战备缓冲）** | 双侧限幅注单（单机默认关闭、可选开启），强制绑定路径 2A 或路径 2B 运维闭环 | **必须先独立逆向并回归验通 1.15.3 卖单附加分表偏移**（未验通绝不单开买单）；10 年离线+实机风口审计达标；联机 fail-closed 0 OOS 验通 |
| **阶段 3（V2 商贸联动与复式货币中性）** | 切换至 Mode B 与经济 v2（`docs/ECONOMY_ROADMAP_V2.md` Stage 3 真实扣款、承运人入账、AI 估价统一源与可选 `building_logistics_warehouse` 内容包）合流 | 随战区 B Stage 3 的 7 项硬 Gate 全部实机绿灯后解锁 |

---

### 6.3 15 类强制离线单测矩阵与当前验证边界

`native/test/test_warehouse_model.cpp` 负责对以下 **15 类离线场景**执行全自动化确定性回归（临时文件仅创建于 `std::filesystem::temp_directory_path()` 且退出必删）：

1. **严格质量守恒**：Mode A 与 Mode B 联合守恒恒等式误差严格 `== 0`；
2. **耐久品折损与小额保底损**：`0.10%/周` 折损及 `1 milli` 极小库存保底损 `>= 1 milli`（封死截断免损）；
3. **分化腐损与阶段 2 高腐损品阻断**：易腐品 / 干粮 / 耐久品分化损耗及 `>= 1.5%/周` 自动注单硬禁；
4. **腐损黑洞永动机防御**：满仓 `>= 80%` 且 `weeksSinceLastRelease >= 4` 禁纯补腐买单、拆建超容锁买至清超+4 周及 `realEntityCashWindfallFixed` 审计；
5. **52 周反低买高卖刷钱压测**：震荡价格下宽死区 + 换向冷却 + 加权 `w` 整型二分限幅 + 装卸运维费 → 净套利利润 `<= 0` 且无蛛网震荡；
6. **消费州/岛屿要塞跨市场备货与战时封锁**：`stateBaseSell == 0` 战前顺畅备货，战时 `seaAccessFixed == 0` 禁买放仓顶住 4 周；
7. **纯产地州市场放仓**：`stateBaseBuy == 0` 在全市场高溢价时经 `D_elig` 顺畅放仓；
8. **正交库容与异常防呆**：无铁路重复计入、0 铁路开局不归零、大修 Mod 未知建筑/商品兜底、负基建防呆、拆港超容露天加速损且不退款、战时 50% 占比不强删既有粮食；
9. **亿级人口极值压测**：硬顶 `100,000` 标准库容与有符号/无符号可移植 128-bit 零溢出；
10. **和平期军工 EMA + 战略保底**：避免和平期未动员导致开战空仓；
11. **Mode B 两阶段握手**：本地直放零运费、跨州补库 Tier 2 不进动态 C、双口径 `rawTransportLA` vs `effectiveSupplySecurityFixed` 与价格平抑互斥；
12. **持久化全防线**：`EndsWithV3Save` 拒写 `.v3`、篡改字节校验失败冷启动、通用 `startWeekIndex` 起始周防撞档、A/B 双槽同周分叉互不破坏、4 槽满优先保护活跃主链、周中 S/L 命中 `ExactCurrentWeek` 绝不双倍扣腐、跨多周/超窗冷启动、Mod 重排 `goodId` 后经 `goodKey` 无损还原、切国零丢仓、以及 `weeksSinceLastRelease` 跨 S/L 持久与 64-bit `digest16` 文件名；
13. **配置解析与草稿延迟生效**：独立 `warehouse_*` 键解析、死区 `< 15%` fail-closed 钳制、`pendingPolicyDraft` 下周边界生效；
14. **性能微基准与确定性位级一致**：1,000 州 × 50 商品单周推进耗时测定，断言两次独立运行 `stateDigest` 与全账本位级一致；
15. **残余跨周与孤岛边界专项（P1-C6 / P1-C7）**：连续多周跨州补库含途损 0 `pending` 泄漏、拆港缩容后在途到货无条件全额入仓守恒 `== 0` 且转 `overflowEvacuation`、全封锁孤岛 `wAccFixed == 0` 禁跨海虚买、以及市场级溢出风口 `marketCashWindfallFixed` 精确核验。

> **诚实验证边界声明**：阶段 0 的上述 15 类单测与双编译器校验仅证明**离线数学模型、守恒律、反刷钱逻辑与伴生持久化格式**的正确性与确定性；**不等价于**已完成 1.15.3 卖单附加分表逆向、实机 120 天五速帧率验收或真实 MSYS2 DLL 集成联调。所有实机写回能力均严格按第 6.2 节门禁逐级解锁。
