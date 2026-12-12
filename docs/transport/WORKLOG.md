# 工作日志（当前有效摘要）

> 早期历史逐轮记录（R1–R293）已归档备份于 `E:\Code\v3-analysis\checkpoints\2026-11-12-r294-economy-stage1\before\docs_backup\WORKLOG.md`，仓库内仅保留活跃里程碑。

### 2026-12-13 — R299 兼容当前加载的 GORA UI+ 1.4.9

先用用户四模配置副本实测 GDP 面板仅五个标签，查到原版市场先前被同名类型替换。复核 1.15.3 MountData 及被调用的当前上下文、挂载链、冻结状态、目录后端，原版无 GORA 保持原归档。仅在未冻结主上下文读实际挂载的目录，GORA 匹配固定文件名及内容 SHA，未知模板、玩家编辑和旧版本拒绝。双版 VFS 及 GUI 夹具通过。`e76df7cc…` 独立四模会话确认挂载早于枚举，KPI 与第六页同在，搜索谷物 40 条、空结果零、清空后 210 条零上传，原生排序 41 行升降序均可用。首次后台计算 266.196 ms，峰值上传帧 905 µs；与无模组基线并非同场对照。正常退出，五输入一致。证据 `live/gora-*`、`panels/`。

### 2026-12-13 — R299 仅显示能够定向的国际海路片段

按 FREIGHT_MODEL §2 与 01 Geography and route fidelity 复核。两版本先失败后通过。关闭游戏句柄后的样本回放中，无多候选回调的 4,162 对原版贸易总量 877257073，完整 3,414 对 589543476、部分 392 对 111820970、其他 356 对 175892627（含未选路的 288 对）。11 笔仅港内段必须匹配唯一海省锚点，保留全部不可画数量。305 个市场共 610 视图的原统计和完整量一致，容量结果逐字节不变。该分布为离线回放，实机另调用按国家选路。证据 `shipping1153/partial`。

### 2026-12-13 — R299 跳过空界面绘制并降低商品刷新开销

独立 D3D11 夹具给宿主设置非全屏视口，修复前返回 9、修复后返回 0。仅在有绘制列表时提交调试 UI，不影响原生箭头、采样或清理。市场商品表按已验证连续字段批读，1.15.1/3 单市场 41 行读取次数降低 41.5%，含不稳定重读、128 行上限及未验证间隙拒绝。经济参数和上一轮 LA 在采集时冻结，界面按当前配置复核后共享同一份只读数据。`-Offline` 套件、两版面板与控制项回归通过。3,650 步冲击测试覆盖高价、缺分母、等于 2%、供应归零及恢复，容量累计 497 项断言通过；外部给定价量，不代表实机十年收敛。

### 2026-12-12 — R299 压缩容量分配、视图与快照复核开销

`88791646…` 为性能优化前的验机版本。原版独立副本 EXE 哈希一致，内置资源挂载成功，世界 1 修订 2 采集 344 ms，英国首次后台计算 2214.551 ms，206 条原生箭头出现在伦敦与北海，首轮每帧最多 16 条、峰值 545 µs，关开一次复用全部。默认关闭时 1,156 州价格差和额外买单为零。正常退出，五输入一致。统一回归执行过程中其他游戏启动，沙箱部署被拒，空闲后重跑沙箱及全部后续运行时检查通过。

依据 01 Performance requirements 与 03 Performance measurement，将相同 68,982 流、1,156 州的脱机回放前后逐项对照。容量瓶颈按州索引，仅重算本轮已变动州，维持原浮点求和顺序和并列裁决。两版 493 项断言及独立随机 10,000 次通过。贸易明细按货物先判过滤、按线路合并吞吐，1,332 种组合结果一致。经济读取按连续字节保存，重叠观测逐条复核，双层夹具中位 29.250 → 15.687 ms，调用数、地址和字节相同。证据见 `shipping1153`、`econ1153/window`、`live/smoke-london-map.png`。

### 2026-12-12 — R299 1.15.3 原生适配和国际货量

重读 00–03 的 Architecture and ownership、Discovery recipes、Geography and route fidelity、Performance requirements、Test in layers 以及 TEST_PROCEDURE。验证当前 EXE 哈希、25+6 个签名、10 个 RTTI、三项隔离机器码夹具（选路 29、排序 64+4、枢纽 12）。1.15.1 无本机 EXE，旧版仅合成回归。新版分组步长及四参选路按当前 ABI，未核实的旧诊断保持关闭。先复现后修复无效索引误命中缓存、容量/销售/配置和阻尼历史变化未更新、原版附加买单漏扣等问题。1.15.3 按原版联机字段及机器状态双重拒绝，字段不可读拒写。

用户许可后在独立桌面用独立 userdir、存档副本及未装物流的原版进程核对。1,156 州、305 市场、54 商品，41 行市场缓存全部匹配，州价格影响缓存与修改表逐州一致。66 组、4,162 对、5,350 项出口合计 877257073（原始 1e5）。+0x870 同键但值均不同，旧 +0x8c0 键交集为零，不能作为新版对照。只读探针无原生选路回调，288 对仍待多选，3,869 笔单选中 455 缺完整几何，保留数量。正常退出，五输入一致。证据 `E:\Code\v3-analysis\checkpoints\2026-12-12-r299-logistics` 下的 live、econ1153、shipping1153、panels。新出现的非本轮游戏按用户指示等待自行退出。

### 2026-12-12 — R299 结算安全、双语诊断和离线测试

按总任务书 §2.4 重读 00–03 全文，重点为所有权、分配、性能、原版生命周期和分层验收。备份与证据在 `E:\Code\v3-analysis\checkpoints\2026-12-12-r299-logistics`。先复现旧代计划回流、2% 等号放行、分母缺失及 `_WaterHeight` 测试桩缺失，再修复。1e5 整数以 128 位中间值严格比较，P1 超标时停单，P2 仍受上限和实时余量限制。无 3A 划账。GUI 用可运输需求加权，加入中英文缺口建议，保留海峡和州按钮。`native/build_tests.ps1 -Offline` 通过，含 486 项容量断言、结算与开关、781 州合成图、双语面板、离屏 GPU、加载器。`suite299.log` 与 `build299.log` 记录离线验证。未覆盖游戏内付费、联机、十年收敛、Gora UI + 或实机重载。

### 2026-12-12 — R298 项目状态审计（`main` / `8b2d263`）

- **范围**。按 `MASTER_PLAN.md` §2.4 接管与验收要求阅读总计划、经济设计、00–03 全文和专题文档，重点核对构建身份、分层验证和交付证据。安装文件与模块清单仅指首次检查的会话，之后按用户指示仅离线收尾。未运行含部署的统一入口、游戏自测或实机回归，未改源码、DLL、游戏及用户配置。
- **兼容性**。本机 `1.15.3` 的 EXE、市场、州模板 SHA256 前缀分别为 `e7fe351a`、`8f59dea7`、`99cd4b6a`，旧门控要求 `fb4ec069`、`7881848f`、`fa5dfdb3`。`test_native_gui.py` 在市场模板处拒绝，独立调用 `patch_state` 也拒绝。报错仍写 1.15.0。安装目录无引导，进程仅加载系统版本库，主体未加载。`Gora UI +` 已启用，兼容性需在原版页签通过后单独验证。
- **离线测试**。`test_helpers.py` 5 项、`verify_embedded.py`、`test_frame_timing.py`、独立重编的 `logistics_capacity_tests` 486 项及 `native_economy_write_tests` 通过。`test_flow_gpu.py` 离屏 WARP 通过 64 组水位和 3 个负对照。独立旧脚本 `test_flow_shader.py` 报 X3004，进程内只补测试桩 `_WaterHeight` 后九套配色均编译通过。
- **3B 复现**。复用 `native/test/native_economy_write_tests.cpp` 的州 7，仅在内存中改变 `stateOutputValue`。额外 25 单 × 30，销售总值依次为 37,499 / 37,500 / 37,501 / 0 时，计划分别为 0 / 25 / 25 / 25 单，双关时计划为空。用户确认以建筑销售总值近似且严格低于 2%。建议分母不可用时跳过该州写入，测试边界、过境限额与定点取整。另见 `overlay.cpp` 的 `PollEconomyWritePlan` 与调试开关，单独关闭一项可能沿用旧计划，需测在途结果失效。界面应区分模型计划与实时截断后的实际写入。
- **历史证据**。复核 `E:\Code\v3-analysis\checkpoints\2026-11-13-r296-stage4-final`。其 `part-b-results.json` 只含 32.5 天，末次 3 州有额外买单，不能证明 10 年利润收敛。`stage4_suite_1_2.py` 指定主体 `60a7174d…`，20 轮结果未记主体哈希。`stage4_state_and_active_probe.py` 等待超时后仍截图，`freight-s4b_state_reload.log` 仅在末行出现 `next world=2`，缺新世界快照及提交。`a25-perf-report.json` 绑定 `eafb15bc…`，每臂 63 秒。复验须保存 EXE 与双 DLL 哈希，重载超时应判失败，确认新世界快照和提交，按规程测足 65 秒。

### 2026-11-13 — R297：根治 `version.dll` 加载截断/损坏 PE 时的“损坏的映像（`0xc000007b`）”系统弹窗

- **根因与修复**：`native/src/proxy.cpp` 的 `LoadFreight` 工作线程在调用 `LoadLibraryExW` 时未设置 `SetThreadErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX)`，导致 G8 `corrupt-core` 测试中写入带 `MZ/PE` 头的截断镜像时由 `ntdll` 同步触发 `csrss.exe` 模态弹窗。已在 `test_freight_loader.py` 先无弹窗复现 `mode=0x0` 失败、补齐 `proxy.cpp` 错误模式包裹与 `corrupt-pe` 用例并重编部署 `version.dll`（`32a1d87c…`，主体 `eafb15bc…` 哈希不变）；实机 `victoria3.exe` 截断镜像测试确认立即静默记录 `error=193` 且系统 `Event ID 26` 零新增。

### 2026-11-13 — R296：Victoria 3 1.15.1 全量迁移、《物流改写》第一版 MVP（阶段 2A–4）闭环与同构建终验

- **1.15.0 → 1.15.1 二进制精确迁移**：针对游戏升级至 `1.15.1`（`fb4ec0698afd3d3b1a785926d57bd5d68c95a4afd04b56f6bd45abd7a5672b15`），完成双 PE 全量 RTTI/指令流/交叉引用比对，定位并修正三处关键结构变化：（1）TLS 存储槽位 `+0x8670→+0x8680`、`+0x86b8→+0x86c8`；（2）命令线程上下文 `TLS+0x34c→+0x53c`；（3）`CMarketPanel`（vtable `0x04873210`）自 `+0x78` 起整体后移 `+0x1D8` 及 `market_panel.gui` 过滤栏外层容器变更。三套直接执行 1.15.1 机器码的 ABI 用例全部通过。
- **阶段 2A（1,156 州实机只读探针）**：在活进程验证基础设施总值（`CState+0x1dc0`）、占用（`+0x1df0`）、铁路产出与运力供给（`CBuildingEconomyDatabase 0x05c7aec0`＋`CState+0xD0/+0x170`）、国际市场接入度（`+0x68`）及 `state_market_access_price_impact`（`+0x60` 与 `[+0x1950]+0x10` Robin-Hood 表在 `1156/1156` 州零误差相等）。
- **阶段 2B & 3（受控价格/运力结算写入与面板 UI）**：新增 `native_state_capacity.h`、`native_economy_write.h` 及 `native_economy_write_tests.cpp`；国际航线与同市场沿海关税同盟残差接入 `C_sea`；`LA` 分母剔除 `UpstreamShortage` 防双重惩罚；`freight.ini` 默认关闭（`economy_beta=0, economy_settle=0` 惰性不挂写钩子）；开启后在 `0x00D9DF00` / `0x00D9E180` 写入受控 `price_impact` 与本地 `transportation` 买单，配合 `<2%` GDP/高价退守 3A 护栏与逐 tick `liveSell - liveVanillaBuy` 实时截断防超卖；原版市场/地区面板新增 LA 卡片/徽章与五因 Tooltip，修正英文 `Single good` 文案。
- **阶段 4（平衡校准与同构建 `eafb15bc…` 全矩阵验收）**：校准实机默认旋钮 `economy_k1=20, economy_c_trans=0.05`；32.5 天模拟中 `229` 州更新价格零越界，兰开夏等亏损铁路运力价从 `£15.08` 精准收敛至 `£30.00` 盈利均衡（`settled_exceeds_sell=0`），切回默认瞬时自愈。同构建完成 A25 六臂三对（P95 `+0.2821/+0.3989/+0.3171 ms`、模拟降幅 `≤0.80%`）、20 轮缓存（`uploads=0 reused=206`）、G8 四例部署＋换装演练、G4 五夹具改图矩阵及生命周期重绑，全部受保护输入与存档逐字节保持。证据：`E:\Code\v3-analysis\checkpoints\2026-11-13-r296-stage4-final`。

### 2026-11-13 — R294–R295：策划 v1.3→v1.4 锁定、阶段 1 容量层（486 断言）与全仓记录瘦身

- 快进合入 R273–R293 工作树，按游戏策划视角重写 `ECONOMY_DESIGN.md` 并锁定第一版 MVP 范围（冻结第 8 节第二版规划）；新增 `native/src/logistics_capacity.h` 与 `logistics_capacity_tests.cpp`（486 项断言先 FAIL 后 PASS）；全仓文档瘦身逾 92%。
