# 当前状态（唯一权威状态源）

**更新时间**：2026-11-13（R297）  
**分支**：本地 `main`（已完成 Victoria 3 `1.15.1` 迁移、《物流改写》第一版 MVP 阶段 1–4 闭环、同构建全矩阵验收及 `version.dll` 静默硬错误修复）

## 1. 交付产物与安装状态

- **引导 DLL**：`dist/version.dll` ＝ 游戏安装目录 `binaries\version.dll`，`781,109 B`，SHA256 `32a1d87ce8ae310e05f12b70c4d4f3695847f818ca5ca577fceeff6eeeac63a0`（R297 补齐 `SetThreadErrorMode` 静默标志，加载截断/损坏 `MZ/PE` 时零弹窗写入 `error=193`）。
- **主体 DLL**：`dist/freight/freight.dll` ＝ 游戏安装目录 `binaries\freight\freight.dll`，`55,159,225 B`，SHA256 `eafb15bc7a3d18a88c2c28c92469c9be2ad475c76a0c4c5b75093d898f3bc381`。
- **目标版本**：Victoria 3 `1.15.1`（`100,221,048 B`，EXE SHA256 `fb4ec0698afd3d3b1a785926d57bd5d68c95a4afd04b56f6bd45abd7a5672b15`）。

## 2. 当前完成度

1. **Victoria 3 `1.15.1` 精确迁移（R296 已完成）**：
   - 完成 `1.15.0` ↔ `1.15.1` 双二进制 RTTI/指令流/交叉引用逐项校验（含 TLS `+0x8670→+0x8680`、`+0x34c→+0x53c` 及 `CMarketPanel +0x1D8` 字段移位）；全部隔离机器码 ABI 用例、统一测试套件与实机加载通过。
2. **《物流改写》第一版 MVP（阶段 1–4，R294–R296 全部完成）**：
   - **阶段 2A**：在 1.15.1 实机只读核对 1,156 州基础设施明细、铁路运力供给（`CBuildingEconomyDatabase`）、国际市场接入度与 `state_market_access_price_impact`（`1156/1156` 州缓存与修正表逐位一致）。
   - **阶段 2B**：国际 `statePairs` 与同市场沿海残差汇入海门 `C_sea`，`freight.ini` 默认只读开关（`economy_beta=0, economy_settle=0` 时零写钩子），受控 `price_impact` 抵消式写入，原版市场/地区面板“物流接入度”卡片/徽章＋五因 Tooltip，ImGui 诊断区，以及英文单商品按钮 `Good → Single good` 修正。
   - **阶段 3**：方案 3B 受控本地 `transportation` 买单注入（`+0x270`/`+0x80`），内置 `<2%` 州总产出与高价自动退守 3A 护栏及 `0x00D9E180` 实时余量防超卖截断；32.5 天实机模拟 `229` 州价格更新零越界，兰开夏等亏损铁路运力价从 `£15.08` 收敛至 `£30.00` 基准盈利价，切回默认后瞬时自愈。
   - **阶段 4**：同构建 `eafb15bc…` 完成 `A01–A27` 全门槛重绑（**25 PASS / 2 PARTIAL**）：六臂三对 P95 `+0.2821/+0.3989/+0.3171 ms`、模拟降幅 `≤0.80%`、20 轮重开 `uploads=0 reused=206`、G8 部署四例＋往返换装、G4 五夹具改图矩阵及同档重载/缩放/最小化全部通过。

## 3. 开放阻塞与后续方向

- 第一版 MVP 已完整交付；[ECONOMY_DESIGN.md](../../ECONOMY_DESIGN.md) 第 8 节**第二版扩展规划**（商品轻重权重 `w_g`、3A 资金全闭环、What-If 基建试算 Tooltip、跨国过境致富三件套等）保持待命，待用户指示后按优先级立项。
- 遗留边界见 [BLOCKERS.md](BLOCKERS.md) 与 [TASKS.md](TASKS.md)。
