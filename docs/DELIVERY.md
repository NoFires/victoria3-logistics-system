# 交付说明（Victoria 3 1.15.0）

本文件是当前玩家交付物的唯一入口；实时状态、验收边界与性能指标见 [STATUS.md](transport/STATUS.md)、[ACCEPTANCE.md](transport/ACCEPTANCE.md)、[PERFORMANCE.md](transport/PERFORMANCE.md)，二期经济改写方案见 [ECONOMY_DESIGN.md](../ECONOMY_DESIGN.md)。

## 1. 当前交付物与身份

| 文件 | SHA256 | 大小 | 说明 |
|---|---|---:|---|
| `dist/version.dll` | `71dae36d7fd52cd9c6eb6de9b63317dd697ffacd80039c82023bf28c08b7962e` | 779,879 B | 引导代理（`binaries\version.dll`） |
| `dist/freight/freight.dll` | `27cefa0a5f601068360aa9be7d7fbadbeca5169b26a69d403a6b9372a1bdb7e0` | 52,197,771 B | 一期正式主体（`binaries\freight\freight.dll`） |
| 历史回滚引导 | `c80204122791ade4a33f5b61ea28ebb3a96f444bbc6ef215e71a6245af67a107` | 779,879 B | `checkpoints\2026-11-06-final-delivery\dist` |
| 历史回滚主体 | `2028e03bc288cd89ff1df23c3dd4f94b9413594636ca2781a183d916c7d9d4a7` | 50,025,206 B | `checkpoints\2026-11-06-final-delivery\dist` |

- **目标 EXE**：Victoria 3 1.15.0（`SHA256 473186e8d8deba993651e0ae4cf02a003b02f5accb99b096a6a0a8bd9506cbaa`）。未知 EXE 哈希自动停用原生钩子与写入。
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

## 3. 原版界面操作

- **市场物流**：打开任意市场面板（如“不列颠市场”）→“物流”页签：查看“原版贸易＋国内模型分配”、贸易量、已铺铁路（MU）、逐商品价格/物流/占比及地图物流带；悬停物流数值可看逐商品国内 Freight 目标/已满足/未满足。
- **筛选与着色**：支持中文/英文搜索、商品分类、“显示/隐藏”、三种颜色模式（热度/单商品/原生绿）及物流列升降序（切州/切市场保持排序方向）。
- **地区本地价格**：打开州面板→“本地价格”页签：查看本州物流列，支持按商品、输入/输出方向、海/陆方式筛选地图货流。
- **原版功能保留**：价格、右键菜单、商品详情四页签均保持原版行为。

## 4. 模型口径

- **一期（当前已装 DLL）**：纯观察性只读。国际贸易保留原版 `1e5` 定点整数；国内物流采用真实已建路网/港口航线上的最小费用流分配（`milli-orders`，展示 `×100` 对齐精度），独立保存并明确标注来源。过滤/悬停/换色只改视图，不改游戏经济。
- **二期阶段 1（R294 源码落地，未改冻结 DLL）**：`native/src/logistics_capacity.h` 已实现 `ECONOMY_DESIGN.md` v1.3 的纯本地容量层与物流接入度 `LA` 计算（默认 `β=0` 保持零经济写入）。

## 5. 验收与性能摘要（冻结构建 `27cefa0a…`）

- **验收矩阵**：`A01–A27` 达 **PASS 25 / PARTIAL 2**（`A12`、`A24`），详见 [ACCEPTANCE.md](transport/ACCEPTANCE.md)。
- **性能与缓存**：六臂三对 65 秒 P95 增量 `+0.379 / +0.430 / +0.394 ms`（≤2 ms），模拟速度零降幅（≤5%）；20 轮重开 `uploads=0 reused=206 pool=206`、峰帧 `529 µs`、内存持平。
- **部署与换装**：缺失（126）/损坏（193）/卸载/重装（0）四例及旧版↔当前版 `deploy.ps1` 往返换装全部通过，受保护输入与运行资源原样保留。

## 6. 已知限制（不冒充通过）

1. **海端 38 条 partial（G2 / A12）**：38 条海路因至少一端本州无 `portTransfers` 落入同地区 peer 海锚回退，原版岸线选择代码未识别；保留已知运量并标注不完整几何，不编造岸线。
2. **生命周期剩余子项（G6 / A24）**：同档重载、缩放往返、最小化/恢复已通过；存档列表对话框行不响应外部注入，需人工点击验证一次跨存档载入；真实 GPU 设备重置需硬件事件触发。
3. **英文单商品按钮文案**：英文环境下按钮显示 `Good`（预期 `Single good`），待下次正式重编 DLL 一并修正。
4. **第三方 UI Mod 冲突**：`Gora UI +` 覆盖原版市场面板模板时，“物流”页签不会挂载；关闭该 UI Mod 即恢复。
