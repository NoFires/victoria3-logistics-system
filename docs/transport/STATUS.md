# 当前状态（唯一权威状态源）

**更新时间**：2026-11-13（R295）  
**分支**：本地 `main`（R295 锁定《物流改写》第一版 MVP 范围并写入 v1.4 第二版扩展规划；底层代码保持 R294 阶段 1 容量层状态）

## 1. 交付产物与安装状态

- **引导 DLL**：`dist/version.dll` ＝ 游戏安装目录 `binaries\version.dll`，`779,879 B`，SHA256 `71dae36d7fd52cd9c6eb6de9b63317dd697ffacd80039c82023bf28c08b7962e`。
- **主体 DLL**：`dist/freight/freight.dll` ＝ 游戏安装目录 `binaries\freight\freight.dll`，`52,197,771 B`，SHA256 `27cefa0a5f601068360aa9be7d7fbadbeca5169b26a69d403a6b9372a1bdb7e0`（一期冻结构建，未在本轮重编以保持 25 PASS 实机证据有效）。
- **目标版本**：Victoria 3 `1.15.0`（EXE SHA256 `473186e8d8deba993651e0ae4cf02a003b02f5accb99b096a6a0a8bd9506cbaa`）。

## 2. 当前完成度

1. **一期可视化基线（冻结构建 `27cefa0a…`）**：
   - `G1 / G3 / G4 / G5 / G7 / G8` 已关闭；`A01–A27` 为 **25 PASS / 2 PARTIAL**（`A12`、`A24`）。
   - 详情见 [ACCEPTANCE.md](ACCEPTANCE.md)、[PERFORMANCE.md](PERFORMANCE.md)、[DELIVERY.md](../DELIVERY.md)。
2. **二期《物流改写》阶段 1（R294 已完成）**：
   - 策划书 [ECONOMY_DESIGN.md](../../ECONOMY_DESIGN.md) 更新至 **v1.4**：冻结**第一版 MVP**（阶段 1–4 当前唯一主线，优先以 3B 受控买单注入落地、补齐国际 `statePairs` 接入海门/`LA`，砍出跨国倒卖与卖港过境权），并补充第 8 节**第二版扩展规划（⏸ 冻结：第一版完成前严禁提前实施）**。
   - 新增纯本地实现 `native/src/logistics_capacity.h` 与回归 `native/test/logistics_capacity_tests.cpp`（接入 `native/build_tests.ps1`），先复现 v1.2 反例失败（90 FAIL），再通过全部 **486 项断言**（含 1.15 四档 PM 算例、`AllocateFreight` 求解器联动及 `data/` 48 州真实派生地图多商品回放），零游戏内存写入。
3. **文档与仓库整洁（R294 已完成）**：
   - 23 份旧记录完整备份至 `E:\Code\v3-analysis\checkpoints\2026-11-12-r294-economy-stage1\before\docs_backup`（2.49 MB），移除 7 份纯历史归档/1.13 过期报告，精简全部活动台账。

## 3. 开放阻塞与下一步

- 开放阻塞见 [BLOCKERS.md](BLOCKERS.md)，待办清单见 [TASKS.md](TASKS.md)。
- **下一步优先级**：
  1. **阶段 2A（只读 RE 探针）**：在 1.15.0（`473186e8…`）静态定位并只读核对每州基础设施（总值/铁路贡献/占用）、`transportation` 本地供给/消费、国际市场接入度运行值及 `state_market_access_price_impact` 修正容器。
  2. **阶段 2B（默认关闭接入）**：实现 `β=0` 默认关闭的价格 `delta` 注入、市场/地区面板物流接入度列与五因归因 Tooltip，顺带修正英文 `Single good` 文案并重跑受影响验收门槛。
