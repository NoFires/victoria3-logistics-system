# 交付说明（Victoria 3 1.15.1 — 含《物流改写》第一版 MVP）

本文件是当前玩家交付物的唯一入口；实时状态、验收边界与性能指标见 [STATUS.md](transport/STATUS.md)、[ACCEPTANCE.md](transport/ACCEPTANCE.md)、[PERFORMANCE.md](transport/PERFORMANCE.md)，经济机制设计见 [ECONOMY_DESIGN.md](../ECONOMY_DESIGN.md)。

## 1. 当前交付物与身份

| 文件 | SHA256 | 大小 | 说明 |
|---|---|---:|---|
| `dist/version.dll` | `32a1d87ce8ae310e05f12b70c4d4f3695847f818ca5ca577fceeff6eeeac63a0` | 781,109 B | 引导代理（`binaries\version.dll`，R297 静默硬错误模式） |
| `dist/freight/freight.dll` | `eafb15bc7a3d18a88c2c28c92469c9be2ad475c76a0c4c5b75093d898f3bc381` | 55,159,225 B | 1.15.1 正式主体＋《物流改写》第一版 MVP（`binaries\freight\freight.dll`） |
| 1.15.0 归档备份主体 | `27cefa0a5f601068360aa9be7d7fbadbeca5169b26a69d403a6b9372a1bdb7e0` | 52,197,771 B | `checkpoints\2026-11-13-r296-v1151\before\dist\freight\freight.dll` |
| 早期回滚主体/引导 | `2028e03b…` / `c8020412…` | 50,025,206 B / 779,879 B | `checkpoints\2026-11-06-final-delivery\dist` |

- **目标 EXE**：Victoria 3 `1.15.1`（`100,221,048 B`，SHA256 `fb4ec0698afd3d3b1a785926d57bd5d68c95a4afd04b56f6bd45abd7a5672b15`）。未知 EXE 哈希自动停用全部原生钩子与经济写入。
- **自包含布局**：`binaries\version.dll` + `binaries\freight\freight.dll`；配置 `freight.ini`、日志 `freight.log`/`loader.log`、缓存与可编辑 GUI/shader 资源均在 `binaries\freight\`，不依赖 playset、外部 Mod 或 Python。

## 2. 构建、测试与部署

```powershell
powershell -ExecutionPolicy Bypass -File native\build.ps1          # 构建双 DLL
powershell -ExecutionPolicy Bypass -File native\build_tests.ps1    # 统一回归入口（游戏须关闭）
python -B tools\verify_embedded.py
python -B tools\test_native_gui.py
python -B tools\test_flow_gpu.py
powershell -ExecutionPolicy Bypass -File tools\selftest.ps1
powershell -ExecutionPolicy Bypass -File deploy.ps1                # 原子安装（游戏须关闭）
powershell -ExecutionPolicy Bypass -File deploy.ps1 -Uninstall     # 卸载并保留配置/可编辑资源
```

## 3. 原版界面操作与《物流改写》开关

- **市场物流页签**：打开任意市场面板→“物流 / Logistics”页签：
  - 顶部三张指标卡显示**贸易量**、**已铺铁路（MU）**与新增的**物流接入度（LA%）**；悬停“物流接入度”可查看本市场基础道路运力、铁路付费运力、估算/结算 `transportation` 买单及五类未满足原因拆解。
  - 支持中文/英文搜索、商品分类、“显示/隐藏”、三种颜色模式（热度 / 单商品 `Single good` / 原生绿）及升降序排序。
- **州本地价格页签**：打开任意州面板→“本地价格”页签：
  - 筛选栏右侧显示本州 **`XX.X% (LA)`** 徽章（悬停查看本州道路/铁路/海门分账与五类未满足原因），商品表显示本州物流列并保持排序方向。
- **受控经济写入开关（默认关闭，100% 原版只读）**：
  - 在 `binaries\freight\freight.ini`（或按 `Insert` 打开调试面板 Economy Rewrite 区）可配置：
    - `economy_beta=0`（默认 `0` 只读；设为 `0.0–1.0` 时向 `state_market_access_price_impact` 注入抵消式 `delta`）
    - `economy_settle=0`（默认 `0` 只读；设为 `1` 时向本地市场注入受控铁路 `transportation` 买单 `D_trans`，含 `<2%` 州产出与高价自动退守 3A 护栏）
    - `economy_k1=20`、`economy_c_trans=0.05`（可按需调优；设 `economy_k1=0` 完全关闭免费基础运力）
  - 置回 `0` 或执行 `deploy.ps1 -Uninstall` 后下一 tick 即刻自愈回逐字节原版，零存档残留；联机会话自动拒绝写入。

## 4. 验收与性能摘要（同构建 `eafb15bc…`）

- **验收矩阵**：`A01–A27` 达 **PASS 25 / PARTIAL 2**（`A12`、`A24`），详见 [ACCEPTANCE.md](transport/ACCEPTANCE.md)。
- **性能与缓存**：六臂三对 63 秒窗口 P95 增量 `+0.2821 / +0.3989 / +0.3171 ms`（≤2.0 ms），模拟速度降幅 `0.80% / 0.00% / 0.00%`（≤5.0%）；20 轮重开 `uploads=0 reused=206 pool=339 cpu_us=0 overrun_frames=0`、RSS 内存平台稳定。
- **32.5 天经济收敛实测**：开启 `beta=1.0, settle=1` 连续模拟 32.5 天，`229` 州更新价格影响且越界州为 `0`；兰开夏等亏损铁路运力价从 `£15.08` 收敛至 `£30.00` 基准盈利价，超卖州恒为 `0`。

## 5. 已知限制（不冒充通过）

1. **海端 38 条 partial（G2 / A12）**：38 条海路因至少一端本州无 `portTransfers` 走同地区 peer 海锚回退，保留已知运量并显式标注 partial，不编造岸线。
2. **生命周期剩余子项（G6 / A24）**：同档重载、缩放往返、最小化/恢复已通过；存档列表对话框行不响应外部注入，真实 GPU 设备丢失需硬件重置事件。
3. **第三方 UI Mod 冲突**：`Gora UI +` 覆盖原版市场面板模板时“物流”页签不挂载；停用该 UI Mod 即恢复。
