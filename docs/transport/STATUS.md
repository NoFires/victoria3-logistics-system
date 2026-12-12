# 当前状态（唯一权威状态源）

**更新时间**：2026-12-12（R298，审计基线 `main` / `8b2d263`）

**首次检查快照**。本机 Victoria 3 为 `1.15.3`（100,431,480 B，SHA256 `e7fe351a1428a6fc402c3c3369e682671a3483c76cebc1969df50c84e8056a25`）。当时游戏目录缺少引导，进程加载的是系统 `VERSION.dll`，未加载 `freight.dll`。EXE 和市场、州面板模板均与 1.15.1 门控不符。会话更换后按用户指示仅离线检查，以下安装状态不代表后续会话。

## 1. 交付产物与安装状态

- **引导 DLL**：`dist/version.dll` 存在，游戏安装目录 `binaries\version.dll` 缺失。`dist` 引导为 `781,109 B`，SHA256 `32a1d87ce8ae310e05f12b70c4d4f3695847f818ca5ca577fceeff6eeeac63a0`。
- **主体 DLL**：`dist/freight/freight.dll` ＝ 游戏安装目录 `binaries\freight\freight.dll`，`55,159,225 B`，SHA256 `eafb15bc7a3d18a88c2c28c92469c9be2ad475c76a0c4c5b75093d898f3bc381`。
- **目标版本**：Victoria 3 `1.15.1`（`100,221,048 B`，EXE SHA256 `fb4ec0698afd3d3b1a785926d57bd5d68c95a4afd04b56f6bd45abd7a5672b15`）。

## 2. 1.15.1 历史交付与复核

1. **Victoria 3 `1.15.1` 精确迁移（R296 已完成）**：
   - 完成 `1.15.0` ↔ `1.15.1` 双二进制 RTTI/指令流/交叉引用逐项校验（含 TLS `+0x8670→+0x8680`、`+0x34c→+0x53c` 及 `CMarketPanel +0x1D8` 字段移位）；全部隔离机器码 ABI 用例、统一测试套件与实机加载通过。
2. **《物流改写》第一版 MVP（R294–R296）**：
   - **阶段 2A**：在 1.15.1 实机只读核对 1,156 州基础设施明细、铁路运力供给（`CBuildingEconomyDatabase`）、国际市场接入度与 `state_market_access_price_impact`（`1156/1156` 州缓存与修正表逐位一致）。
   - **阶段 2B**：国际 `statePairs` 与同市场沿海残差汇入海门 `C_sea`，`freight.ini` 默认只读开关（`economy_beta=0, economy_settle=0` 时零写钩子），受控 `price_impact` 抵消式写入，原版市场/地区面板“物流接入度”卡片/徽章＋五因 Tooltip，ImGui 诊断区，以及英文单商品按钮 `Good → Single good` 修正。
   - **阶段 3**：3B 有实时余量截断。32.5 天模拟末次采样有 229 州价格影响变化，3 州有额外买单，未见超卖。尚缺 10 年价格与利润收敛证据。超限时限制买单，未验证 3A 真实扣费。
   - **阶段 4**：原表为 **25 PASS / 2 PARTIAL**（A12、A24）。R298 复核发现 A20/A23 的 20 轮缓存、内存结果缺少交付主体哈希绑定，A24 同档重载缺少新世界快照与提交，A25 三对 P95 增量均小于 0.4 ms，但每臂 63 秒短于规程的 65 秒。详见 [WORKLOG.md](WORKLOG.md)。

## 3. 开放阻塞与后续方向

- **先恢复可用性**。重新验证 1.15.3 原生接口和两份 GUI 模板，部署前检查 EXE 与双 DLL，再分开验收原版和首次检查时启用的 `Gora UI +`。不能仅恢复旧引导或替换哈希。
- **经济写入保持默认关闭**。用户确认按建筑销售总值近似，要求严格低于 2%。离线复现恰好 2% 和零分母仍生成计划。还应验证单独关停一个开关时旧计划立即失效，并区分界面计划量与实际买单。
- 补验上述生命周期、性能、长期经济指标后再评估第二版。[ECONOMY_DESIGN.md](../../ECONOMY_DESIGN.md) 第 8 节继续冻结。
- 遗留边界见 [BLOCKERS.md](BLOCKERS.md) 与 [TASKS.md](TASKS.md)。
