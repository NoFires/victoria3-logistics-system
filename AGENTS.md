# AGENTS.md — 本仓库的稳定约束、构建入口与工作日志

> 用途：给下一个接手的编码 AI 的最短入口。**不替代** `MASTER_PLAN.md`、`ECONOMY_DESIGN.md` 与四份原始消息文档。
> 每次完成一个有意义的工作单元，必须更新本文件第 6 节「进度日志」以及 `docs/transport/STATUS.md`。
> 仓库实际文件为 `AGENTS.md`；用户所称 agent.md 的工作记录统一维护于本文件，避免另建重复日志。

## 1. 阅读顺序与裁决

1. `MASTER_PLAN.md`（一期总任务书，含第 2.4 节按主题重读要求）与 `ECONOMY_DESIGN.md`（二期《物流改写》策划书）
2. `00_START_HERE.md`、`01_IMPLEMENTATION_PROMPT.md`、`02_NATIVE_DISCOVERY.md`、`03_TESTING_AND_TROUBLESHOOTING.md`（**完整读**）
3. 本文件
4. `docs/transport/COORDINATION.md` → `STATUS.md` → `TASKS.md` → `BLOCKERS.md` → `DECISIONS.md` → `WORKLOG.md`
5. 按当前主题读 `FREIGHT_MODEL.md`、`NATIVE_GUI_PLAN.md`、`TEST_PROCEDURE.md`、`native/PROFILE.md`

裁决：用户最新要求 > ECONOMY_DESIGN / MASTER_PLAN > 原始四文档；当前代码/二进制/实测 > 旧报告。事实、推测、决策分开写。

### 1.1 编码前思考

- 明确假设，不确定时询问，不靠猜测推进。
- 存在歧义时列出多种解释，不默默选定单一方案。
- 有明显更简单的做法时，直接指出优化思路。
- 发现代码矛盾或逻辑不一致时，暂停受影响的工作，说明矛盾并请求澄清。

### 1.2 简洁优先

- 用最少的代码解决问题，避免冗余实现。
- 不为一次性需求创建抽象层或复杂架构。
- 不为“未来可能用到”的场景增加扩展性或配置项。
- 当前任务涉及的代码可大幅精简时，主动简化；不借此重构无关模块。
- 以资深工程师视角检查复杂度，过于复杂的实现应先简化再交付。

### 1.3 精准修改

- 仅修改与当前任务直接相关的内容。
- 不顺手优化相邻代码、注释或排版。
- 不重构原本正常且与当前任务无关的模块。
- 匹配项目现有代码风格，保留原有编码习惯。
- 删除因本次修改产生的无效导入和废弃变量。
- 原有死代码或冗余内容仅作文字提醒，不擅自删除。

### 1.4 目标驱动执行

- 执行前定义清晰、可验证的成功标准。
- 修复 Bug：先用用例复现，再修复至用例通过。
- 新增校验：覆盖异常输入，确保相关测试通过。
- 代码重构：完成后运行原有相关测试，确认行为保持正确。
- 多步骤复杂任务：先给出简短计划，为每一步标明验证方式。

## 2. 不可违反的稳定约束

- **DLL 自包含交付**：玩家产物为 `dist/version.dll` 引导＋`dist/freight/freight.dll` 主体；引导留 EXE 同目录，主体及 `freight.ini`／`freight.log`／缓存集中到 `binaries\freight\`，不依赖 playset／外部 Mod／Python／手工资源；配置与缓存原子写入。
- **原版 UI 是正式界面**：市场/地区/商品面板承担正式交互；ImGui 仅调试、默认关闭，正式箭头不得依赖其可见状态。
- **优先复用原版函数**：搜索、分类、排序及其他原版已有能力尽量复用当前版本已验证入口；只有原版确实缺少所需能力时才补最小实现，记录差异与验证，不并行重写原版流程。
- **数据语义**：`targetImport`、`allocatedImport`、`unmetDemand`、区段吞吐、工作量与费用分开。国际原版贸易保留 `1e5` 整数，国内物流用最终模型分配并明确标注；国内目标／满足／未满足分开，线宽不使用未满足需求。缺几何与缺数量分开；未知不伪装成零或测试值。
- **经济写入门控**：一期可视化操作（过滤、悬停、换色、显示/隐藏）严格只读；二期《物流改写》（`ECONOMY_DESIGN.md`）仅允许已验证的 `state_market_access_price_impact` 抵消注入与 `transportation` 消耗结算两处受控写入，且默认关闭（`β=0`）、联机自动拒绝、卸载后派生式自愈。
- **地图身份**：运行州 ID、引擎州定义 ID 与派生地图 ID 分开；正式关系读取当前运行对象、定义、省份及样条，禁止写死 ID→key 地图表。改图须绑定当前实际数据版本，不能将原版图冒充兼容。
- **线程与所有权**：渲染回调不扫描州/建筑数据库、不跑分配/Dijkstra、不等模拟锁、不执行 GUI 脚本效果。worker 不持 engine 指针。异步结果必须带 `world`/`revision`/generation，过期丢弃。
- **原生安全**：未验证 ABI/生命周期保持 disabled；不跨构建复用地址、不按“第一个候选”取值、不全局改共享 vtable、不重构造已注册对象。
- **单写者与分支协调**：同一迁移任务同一时间只允许一个活动工作区／分支。开工前运行 `python tools\agent_preflight.py`，用 `--claim "任务" --owner <会话ID> --round R2xx` 登记共享 claim；收工 `--release`。
- **不破坏用户工作**：改源码或批量精简前备份到 `E:\Code\v3-analysis\checkpoints\<日期>-<主题>`，不盲目恢复旧 `dist`；未经要求不强推远程或改写远程历史。
- **证据层级**：静态候选 → helper/模型测试 → native harness → DLL 加载 → 原生提交 → 实机可见 → 全交互/生命周期/性能。前一层不证明后一层。
- **不越权操作**：游戏运行且文件被锁时不强替 DLL，不自动结束可能含未保存进度的游戏；部署/卸载只按 `deploy.ps1`。
- **文件编码**：Markdown 必须 UTF-8（无 BOM）。不要用 PowerShell 无编码管道改写中文文档；用编辑工具或显式 UTF-8 无 BOM 写入。

## 3. 构建、测试、部署

```powershell
python tools\agent_preflight.py                                    # 开工前预检；收工 --release
powershell -ExecutionPolicy Bypass -File native\build.ps1          # dist\version.dll + dist\freight\freight.dll
powershell -ExecutionPolicy Bypass -File native\build_tests.ps1    # native\build\tests（游戏需关闭）
python -B tools\verify_embedded.py
python -B tools\test_native_gui.py
powershell -ExecutionPolicy Bypass -File tools\test_native_gui_runtime.ps1
python -B tools\test_flow_gpu.py
powershell -ExecutionPolicy Bypass -File tools\selftest.ps1        # 游戏需关闭
powershell -ExecutionPolicy Bypass -File tools\test_debug_default.ps1
powershell -ExecutionPolicy Bypass -File deploy.ps1                # 游戏需关闭
powershell -ExecutionPolicy Bypass -File deploy.ps1 -Uninstall
```

工具链固定 `E:\Program\C Compiler\MSYS2\ucrt64\bin`（调用 `g++` 前须置入 `PATH`，否则退出码 1 且无输出）。删除 `native\build` 后需完整构建；`-ResourcesOnly` 不重建缺失对象。

运行时只读诊断（需游戏正在运行并暂停，PROCESS_VM_READ 只读，不接入 `build_tests.ps1`）：
- `native\test\live_panel_probe.cpp`：复核 `market_panel.h` / `state_panel.h` 生产解码。
- `native\test\live_shipping_probe.cpp`：`--world-trade <商品数> --port-access` 只读核对贸易与港内段。

## 4. 目录边界

| 路径 | 说明 |
|---|---|
| `native/src` | 原生实现与二期经济改写模型；`game.cpp`/`offsets.h` 使用精确版本门控，默认 1.15.3 |
| `native/test` | 回归测试；新增测试必须接入 `native/build_tests.ps1` |
| `data/` | 五份派生地图数据，参与 DLL 资源打包，**不可删** |
| `native/assets`、`native/third_party` | GUI/shader 片段与 ImGui/MinHook，**不可删** |
| `tools/` | 离线分析/生成/验证脚本，不是运行时依赖 |
| `dist/version.dll`、`dist/freight/freight.dll` | 引导与主体，唯一两份玩家 DLL |
| `native/build/` | 可再生中间产物（已忽略） |
| `docs/transport/` | 状态/任务/决策/阻塞/能力/验收/性能/知识记录 |

## 5. 当前状态与恢复入口

- **交付与本机**。R299 已在 1.15.3 安装引导 `32a1d87c…` 和主体 `f4fc0cae…`。不同版本不能复用原生入口。
- **验收边界**。同档重载与 20 轮缓存已验证。价格恢复、长期经济、性能与设备生命周期仍有风险，详见 [STATUS.md](docs/transport/STATUS.md)。第二版保持冻结。
- **恢复入口**：先读 [STATUS.md](docs/transport/STATUS.md) → [TASKS.md](docs/transport/TASKS.md) → [ECONOMY_DESIGN.md](ECONOMY_DESIGN.md)；交付信息见 [DELIVERY.md](docs/DELIVERY.md)。

## 6. 进度日志（精简保留当前里程碑，最新在上）

### 2026-12-13 — R299 1.15.3 经济、回归与交付边界

**1.15.3 经济实测**。独立存档双开 33 日，245 州价格影响变化，3 州新增买单，暂停时最高占销售总值 1.5182%，无新增超卖。双关后 12.25 日买单归零，50 日后仍有 100 州价格缓存存在差异，建议保持默认关闭。

### 2026-12-13 — R299 分离地图阶段与 Present 计时，复核同档重载

**同构建性能**。`f4fc0cae…` 已部署。20 轮均复用 210 条且上传 0。六臂模拟降幅最大 0.031%，地图阶段 P95 增量 3.72–7.86 ms，高于 2 ms 目标。遮挡环境无正式 Present 样本。原版同档重载后世界 2 重新采集并提交。

### 2026-12-13 — R299 兼容当前加载的 GORA UI+ 1.4.9

**四模组合**。已复现 GORA UI+ 覆盖市场面板。1.15.3 启动时从实际挂载的文件夹和精确模板内容识别 1.4.9，用本地派生的单文件 GUI 包保留原页和物流入口。用户 Mod 与播放集未改。

### 2026-12-13 — R299 仅显示能够定向的国际海路片段

**国际缺港**。单端可确定方向时显示已有几何，缺失的另一端不借港、不画直线。完整、部分和缺失分开，原始量不随几何变化。

### 2026-12-13 — R299 跳过空界面绘制并降低商品刷新开销

**面板性能**。隐藏调试窗口时不绑定 D3D11 渲染目标或覆盖游戏视口。41 行商品读取从 786 降至 460 次，仍完整复核。采集时填入经济参数，界面不再复制整张贸易表。

### 2026-12-12 — R299 压缩容量分配、视图与快照复核开销

**实机基线与性能改进**。独立副本的 1.15.3 首次运行成功，英国市场可见 206 条箭头、288 笔按国家选择路线，默认经济零写入。后续以同局只读样本离线回放，容量求解按州增量更新，首次计算中位耗时从 2729 降到 316 ms。仍需同构建实机计时。

### 2026-12-12 — R299 1.15.3 原生适配和国际货量

**1.15.3 候选**。构建默认使用 1.15.3，旧版可单独指定 `-Profile 1.15.1`。按逐州出口原始定点数量和交易对方国家的原生选路汇总，保留旧版独立交叉验证。静态身份、三项隔离 ABI、暂停原版只读验证通过。尚未部署或验证新版实绘、结算和性能。

### 2026-12-12 — R299 结算安全、双语诊断和离线测试

**3B 与原版面板**。按州内建筑销售总值严格限制买单，缺失分母或价格时停单，写入前复核。关闭任一开关立即废弃计划。市场与州的中英提示区分供需缺口、容量和计划量，兼容 1.15.3 原版海峡标签。离线套件通过，未部署，未做实机验收。

### 2026-12-12 — R298 项目状态审计

核对 EXE、双 DLL、加载模块及 GUI 模板，确认当前 1.15.3 未适配。用户确认 3B 按州内建筑销售总值近似，注入占比严格低于 2%。离线复现恰好 2% 和分母为零仍生成买单计划。测试结果、历史证据缺口和复验条件见 [WORKLOG.md](docs/transport/WORKLOG.md)。本轮仅更新记录，未改源码、部署或操作游戏。

### 2026-11-13 — R297：根治 `version.dll` 加载截断/损坏 PE 时的“损坏的映像（`0xc000007b`）”系统弹窗

定位 18:04–18:41 部署测试期间出现的 `victoria3.exe - 损坏的映像 (0xc000007b)` 根因：`native/src/proxy.cpp` 工作线程调用 `LoadLibraryExW` 未设 `SEM_FAILCRITICALERRORS`，遇到带 `MZ/PE` 头的截断镜像时由 `ntdll` 触发 `csrss.exe` 模态弹窗。先在 `tools/test_freight_loader.py` 无弹窗复现 `mode=0x0` 失败，再补入 `SetThreadErrorMode` 与 `corrupt-pe` 用例并重编部署 `version.dll`（`32a1d87c…`，主体 `eafb15bc…` 哈希不变）；实机 `victoria3.exe` 截断镜像测试与全套官方门控零弹窗通过（系统 `Event ID 26` 零新增）。

### 2026-11-13 — R296：Victoria 3 1.15.1 全量迁移、《物流改写》第一版 MVP（阶段 2A–4）闭环与同构建终验

1. **1.15.1 精确迁移**：完成 `1.15.0` ↔ `1.15.1`（`fb4ec069…`）全量 RVA/vtable/结构体偏移校验（修正 TLS `+0x8680`/`+0x86c8`、命令上下文 `TLS+0x53c`、`CMarketPanel +0x1D8` 及过滤栏容器），三套真机码 ABI harness 与统一测试套件全过。
2. **阶段 2A–3 落地**：1,156 州四字段实机探针 100% 匹配；新增 `native_state_capacity.h`、`native_economy_write.h` 及回归用例；国际与同市场海门汇入、`LA` 剔除 `UpstreamShortage` 双重惩罚、`freight.ini` 默认关闭惰性写钩子、受控 `price_impact` 与本地 `transportation` 买单注入（含 `<2%` GDP/高价退守 3A 护栏与 `0x00D9E180` 实时余量防超卖）、市场/州面板 LA 卡片/徽章/五因 Tooltip 及英文 `Single good` 修正全部实机通过。
3. **阶段 4 校准与同构建 `eafb15bc…` 终验**：校准 `economy_k1=20, economy_c_trans=0.05`；32.5 天模拟 `229` 州更新价格零越界、亏损铁路从 `£15.08` 收敛至 `£30.00` 盈利均衡（`settled_exceeds_sell=0`）、关闭即刻自愈。同构建完成 A25 六臂三对（P95 `+0.2821/+0.3989/+0.3171 ms`、模拟降幅 `≤0.80%`）、20 轮缓存（`uploads=0 reused=206`）、G8 四例部署＋换装演练、G4 五夹具改图矩阵及生命周期重绑，五项输入与存档逐字节保持。

### 2026-11-13 — R295：锁定《物流改写》第一版 MVP 范围并写入第二版扩展规划（v1.4）

- 更新 [ECONOMY_DESIGN.md](ECONOMY_DESIGN.md) 至 v1.4，并同步 [MASTER_PLAN.md](MASTER_PLAN.md)、[TASKS.md](docs/transport/TASKS.md) 与 [STATUS.md](docs/transport/STATUS.md)：明确**第一版 MVP（阶段 1–4）为唯一主线**，要求接手 Agent 必须先完成并验收第一版，严禁在第一版完结前提前实施第 8 节的第二版扩展。
- 冻结第一版口径：砍出内陆倒卖、卖港口过境权收费与跨独立市场陆桥；阶段 2 补齐国际 `statePairs` 对起终州海门 `C_sea` 与 `LA` 的计入；阶段 3 优先按方案 3B（`< 2%` GDP 与 10 年收敛门控）最快闭合；第二版规划含 `w_g` 轻重分化、3A 资金闭环＋水运利益、What-If 试算、跨国中转三件套及地形/港级/焦土。

### 2026-11-13 — R294：合并 R293 工作树、深化 ECONOMY_DESIGN.md v1.3、落地阶段 1 容量层并全仓精简文档

1. 快进合并 `worktree-r273-g2-static-retraction`（`3129dda..ef5fad5`）到 `main`；清理陈旧锁并将 `probe-addresses.json` 与 23 份旧文档备份至 `E:\Code\v3-analysis\checkpoints\2026-11-12-r294-economy-stage1\before`。
2. 核实本机 Victoria 3 1.15 原版定义（`state_infrastructure_add=3`、`state_market_access_price_impact=0.75`、铁路三代 PM 运力/基建双产出、河流特质 `+15/+20`），将 `ECONOMY_DESIGN.md` 升级为 v1.3（消除铁路基建免费运力自噬、确立 P1 端点民生优先于 P2 过境、双向 `LA`、正交海门、五类守恒未满足拆解及 `β=0` 逐字节原版门控）。
3. 新增 `native/src/logistics_capacity.h` 与 `native/test/logistics_capacity_tests.cpp` 并接入 `native/build_tests.ps1`：先以 v1.2 朴素公式复现 90 项反例失败，再通过 v1.3 正式实现全部 486 项断言（含 48 州真实 `data/` 地图回放与 `AllocateFreight` 联动）；冻结双 DLL 哈希不变。
4. 按精简要求删除 7 份已完成归档/1.13 过期报告并压缩全部活动记录。

### 2026-11-10 — R262–R293（合入主干）：冻结构建 `27cefa0a…` 验收收口（25 PASS / 2 PARTIAL）

完成 G1 三作用域逐商品需求账与过滤不变量（R262/R263/R287）、G7 六臂三对 P95 ≤+0.430 ms 与 20 轮缓存（R264）、G4 改图五夹具（R265/R267）、G8 部署四例与 `deploy.ps1` 换装演练（R266/R280）、G6 同档重载/缩放/最小化（R268）、G5 交互/排序/三色/双语/伦敦远近景矩阵（R269/R282–R291）；撤回 R272 静态误判并核实 38 条 partial 海路均缺本州 `portTransfers`（R273/R275）。
