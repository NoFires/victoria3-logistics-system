# 工作日志（当前有效摘要）

> 早期历史逐轮记录（R1–R293）已归档备份于 `E:\Code\v3-analysis\checkpoints\2026-11-12-r294-economy-stage1\before\docs_backup\WORKLOG.md`，仓库内仅保留活跃里程碑。

### 2026-11-13 — R297：根治 `version.dll` 加载截断/损坏 PE 时的“损坏的映像（`0xc000007b`）”系统弹窗

- **根因与修复**：`native/src/proxy.cpp` 的 `LoadFreight` 工作线程在调用 `LoadLibraryExW` 时未设置 `SetThreadErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX)`，导致 G8 `corrupt-core` 测试中写入带 `MZ/PE` 头的截断镜像时由 `ntdll` 同步触发 `csrss.exe` 模态弹窗。已在 `test_freight_loader.py` 先无弹窗复现 `mode=0x0` 失败、补齐 `proxy.cpp` 错误模式包裹与 `corrupt-pe` 用例并重编部署 `version.dll`（`32a1d87c…`，主体 `eafb15bc…` 哈希不变）；实机 `victoria3.exe` 截断镜像测试确认立即静默记录 `error=193` 且系统 `Event ID 26` 零新增。

### 2026-11-13 — R296：Victoria 3 1.15.1 全量迁移、《物流改写》第一版 MVP（阶段 2A–4）闭环与同构建终验

- **1.15.0 → 1.15.1 二进制精确迁移**：针对游戏升级至 `1.15.1`（`fb4ec0698afd3d3b1a785926d57bd5d68c95a4afd04b56f6bd45abd7a5672b15`），完成双 PE 全量 RTTI/指令流/交叉引用比对，定位并修正三处关键结构变化：（1）TLS 存储槽位 `+0x8670→+0x8680`、`+0x86b8→+0x86c8`；（2）命令线程上下文 `TLS+0x34c→+0x53c`；（3）`CMarketPanel`（vtable `0x04873210`）自 `+0x78` 起整体后移 `+0x1D8` 及 `market_panel.gui` 过滤栏外层容器变更。三套直接执行 1.15.1 机器码的 ABI 用例全部通过。
- **阶段 2A（1,156 州实机只读探针）**：在活进程验证基础设施总值（`CState+0x1dc0`）、占用（`+0x1df0`）、铁路产出与运力供给（`CBuildingEconomyDatabase 0x05c7aec0`＋`CState+0xD0/+0x170`）、国际市场接入度（`+0x68`）及 `state_market_access_price_impact`（`+0x60` 与 `[+0x1950]+0x10` Robin-Hood 表在 `1156/1156` 州零误差相等）。
- **阶段 2B & 3（受控价格/运力结算写入与面板 UI）**：新增 `native_state_capacity.h`、`native_economy_write.h` 及 `native_economy_write_tests.cpp`；国际航线与同市场沿海关税同盟残差接入 `C_sea`；`LA` 分母剔除 `UpstreamShortage` 防双重惩罚；`freight.ini` 默认关闭（`economy_beta=0, economy_settle=0` 惰性不挂写钩子）；开启后在 `0x00D9DF00` / `0x00D9E180` 写入受控 `price_impact` 与本地 `transportation` 买单，配合 `<2%` GDP/高价退守 3A 护栏与逐 tick `liveSell - liveVanillaBuy` 实时截断防超卖；原版市场/地区面板新增 LA 卡片/徽章与五因 Tooltip，修正英文 `Single good` 文案。
- **阶段 4（平衡校准与同构建 `eafb15bc…` 全矩阵验收）**：校准实机默认旋钮 `economy_k1=20, economy_c_trans=0.05`；32.5 天模拟中 `229` 州更新价格零越界，兰开夏等亏损铁路运力价从 `£15.08` 精准收敛至 `£30.00` 盈利均衡（`settled_exceeds_sell=0`），切回默认瞬时自愈。同构建完成 A25 六臂三对（P95 `+0.2821/+0.3989/+0.3171 ms`、模拟降幅 `≤0.80%`）、20 轮缓存（`uploads=0 reused=206`）、G8 四例部署＋换装演练、G4 五夹具改图矩阵及生命周期重绑，全部受保护输入与存档逐字节保持。证据：`E:\Code\v3-analysis\checkpoints\2026-11-13-r296-stage4-final`。

### 2026-11-13 — R294–R295：策划 v1.3→v1.4 锁定、阶段 1 容量层（486 断言）与全仓记录瘦身

- 快进合入 R273–R293 工作树，按游戏策划视角重写 `ECONOMY_DESIGN.md` 并锁定第一版 MVP 范围（冻结第 8 节第二版规划）；新增 `native/src/logistics_capacity.h` 与 `logistics_capacity_tests.cpp`（486 项断言先 FAIL 后 PASS）；全仓文档瘦身逾 92%。
