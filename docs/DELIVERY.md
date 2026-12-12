# 交付说明（Victoria 3 1.15.3，Windows x64）

本文件是当前玩家交付物的唯一入口；实时状态、验收边界与性能指标见 [STATUS.md](transport/STATUS.md)、[ACCEPTANCE.md](transport/ACCEPTANCE.md)、[PERFORMANCE.md](transport/PERFORMANCE.md)，经济机制设计见 [ECONOMY_DESIGN.md](../ECONOMY_DESIGN.md)。

## 1. 当前交付物与身份

| 文件 | SHA256 | 大小 | 说明 |
|---|---|---:|---|
| `dist/version.dll` | `32a1d87ce8ae310e05f12b70c4d4f3695847f818ca5ca577fceeff6eeeac63a0` | 781,109 B | 引导代理（`binaries\version.dll`，R297 静默硬错误模式） |
| `dist/freight/freight.dll` | `f4fc0cae4e49fafaae08b85e08773615b573e29088e6e68c78b904e94d55b942` | 55,349,751 B | 1.15.3 主体，含可选经济改写（`binaries\freight\freight.dll`） |
| 本机目标 EXE | `e7fe351a1428a6fc402c3c3369e682671a3483c76cebc1969df50c84e8056a25` | 100,431,480 B | Victoria 3 1.15.3，仅用于核对，不随包分发 |

- **版本要求**。若 EXE 不匹配，请等待对应版本的适配。不要混装旧主体。前一版备份位于本机 `E:\Code\v3-analysis\checkpoints\2026-12-12-r299-logistics\before`。
- **自包含布局**：`binaries\version.dll` + `binaries\freight\freight.dll`；配置 `freight.ini`、日志 `freight.log`/`loader.log`、缓存与可编辑 GUI/shader 资源均在 `binaries\freight\`，不依赖 playset、外部 Mod 或 Python。

## 2. 安装与卸载

如果已有本版 `dist`，请关闭游戏，在仓库根目录执行 `powershell -ExecutionPolicy Bypass -File deploy.ps1`。正常启动游戏，在市场面板寻找“物流”。若页签缺失，先看 `binaries\freight\loader.log` 是否已加载主体，再用 `freight.log` 核对游戏版本、资源挂载和界面模板。卸载同样需要先关闭游戏，执行下方最后一条命令。

以下包含开发者从源码构建及回归的命令。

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
    - `economy_beta=0` 关闭价格影响，开启时取值大于 0、至多 1。
    - `economy_settle=0` 关闭运力结算，设为 1 后按可用余量增加本地铁路运力买单。额外买单价值必须严格低于州内建筑销售总值的 2%。缺少有效分母、价格或触发高价保护时会限制或停止买单。没有 3A 真实扣费。
    - `economy_k1=20`、`economy_c_trans=0.05` 为默认换算参数。
  - 两个开关分别生效。恢复只读请**同时关闭**，等待原版重算。手工编辑 ini 请在退出游戏后进行。联机或无法确认单机状态时禁止写入。**建议保持默认关闭，只用存档副本试验。** 本轮双关后 12.25 个游戏日额外运力买单已消失，50 日后仍有 100 州的价格影响缓存与原版修正不同。不能保证停用或卸载后立即恢复。

## 4. 适用范围

- 国际货量取自 1.15.3 原版逐州出口明细。国内物流由模型分配。路线缺一端几何时只绘制可确认的片段，数量保留，不能按箭头长度反推货量。
- 已验证原版与目录挂载、模板精确匹配的 GORA UI+ 1.4.9。玩家修改过界面文件时保留修改。其他 UI 覆盖、压缩包和不同模板组合可能缺少物流页。
- 1.15.3 逐项结果见 [验收记录](transport/ACCEPTANCE.md)，地图间隔与模拟速度见 [性能记录](transport/PERFORMANCE.md)。旧版通过项不自动沿用。
