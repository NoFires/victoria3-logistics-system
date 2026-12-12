# 国内货流与几何模型口径（当前有效规范）

本文件记录当前 `native/src/` 生效的一期路由/几何口径与二期容量层衔接规范；二期完整经济公式见 [ECONOMY_DESIGN.md](ECONOMY_DESIGN.md) v1.4。

## 1. 国际原版贸易与国内模型分界

- **国际原版记录**：保留引擎 `1e5` 定点整数精度与原版已选航线，不重复进国内分配求解器。1.15.3 汇总逐州出口明细，多候选按原版交易方国家选路。旧版独立枢纽出口总表仅用于 1.15.1 交叉校验。
- **国内净余缺计算**（每市场、每州、每商品先在原生精度汇总原版进出量，再除以 `100` 转 `milli-orders`）：
  - `effective_supply = local_production + original_incoming`
  - `effective_demand = local_consumption + original_outgoing`
  - `surplus = max(effective_supply - effective_demand, 0)`，`target_import = max(effective_demand - effective_supply, 0)`
- **国内 MCMF 分配**：仅对剩余 `surplus` / `target_import` 在同市场真实可用陆路（`CTravelConnection`）与本国港口航线（`CShippingLane` kind0）上独立求解最小费用最大流；默认费率假设为地面 `1.0`、已建铁路 `0.4`、海路 `0.25`。分属州多主陆地枢纽按升序锚点集合多门注入。
- **Freight 中转需求**：分配前按默认系数 `1` 核算目标需求，最终到货满足需求，上游短缺与断路保留为未满足；商品行与作用域总账严格守恒，筛选/悬停不改原账。

## 2. 物理连通、几何完整性与视图规则

- **连通与可见几何分离**：具有非空原版路径的 `kind0` 航线或重合端点的有效 `kind6` 港内段保留真实原版距离（`fixed1e5`）参与连通与分配，跳过零跨度退化三角形，不清零已知运量。
- **海路方向与 partial 边界**：海区 key 仅代表成员关系而非航向；单端港口或同地区唯一 `type5` 海侧见证可定向现有海段链，缺少本州港内接入端显式标记 `partial`（历史 1.15.1 样本为 38 条，数量随存档与版本变化），绝不借用外国港口陆路或画直线补段。
- **地图着色与八档线宽**：支持地区输入绿/输出橙、市场热度（`q / max_q`）、单商品五色循环与原生建筑绿；八档线宽比例 `2:3:4:6:8:12:16:24` 对应数量阈值 `10 / 50 / 200 / 500 / 2000 / 5000 / 20000`（仅按已分配最终数量计算，0 不画，未知显示 `--`）。
- **已铺铁路统计**：按同属当前市场的已建 `type4` 物理 strip 并集累计二维控制点折线长度（单位 `MU`，非标定公里），与货流筛选无关。

## 3. 二期容量层桥接（`native/src/logistics_capacity.h`）

- `BuildLogisticsCapacityInputsFromFreight(...)` 将 `AllocateFreight` 的每商品平衡表与货流边序列无损映射为每州双向端点目标、上游短缺/物理断路未满足及候选状态访问链（含海门标记）。
- `EvaluateLogisticsCapacity(...)` 执行非铁路净基础设施防自噬核算、P1 端点民生优先于 P2 纯过境的逐级瓶颈水填充、正交海门限流、双向 `LA` 与五因守恒归因。
