# 当前开放阻塞（仅保留未解决项）

1. **阶段 2A 原生字段尚未定位（二期前置）**：`ECONOMY_DESIGN.md` v1.3 所需的四项 1.15.0 运行时字段（州基础设施明细、可用 `transportation` 供给、国际市场接入度运行值、`state_market_access_price_impact` 修正槽位与安全写窗口）尚待 Ghidra 静态分析＋`PROCESS_VM_READ` 只读探针逐一核实；未验证前所有经济写入保持 disabled。
2. **海端 38 条 partial 缺原版岸线选择证据（G2 / A12）**：R273 已撤回 R272 误判的五个静态锚点；R275 核实 38/38 条 partial 海路均因至少一端本州无 `portTransfers` 落入同地区 peer 海锚回退（`native_trade_geometry.h:61`）。在定位真实岸线选择逻辑前只能显式标注缺几何，禁止硬编码或猜测补线。
3. **跨存档列表输入不可自动化与硬件设备重置（G6 / A24）**：基线 UI 下暂停菜单与“载入游戏”按钮可触发，但对话框内的存档列表行与“载入”按钮不响应 `PostMessage`/真实光标/键盘注入（R277/R292）；真实 D3D11 设备丢失需硬件/驱动重置事件，无法用窗口缩放冒充。
4. **第三方 `Gora UI +` Mod 覆盖市场面板模板（R262）**：启用 `Gora UI +` 时原版市场面板页签容器锚点被替换，`ironroad_logistics` 页签不挂载（`owner=0`）；停用该 UI Mod 时完全正常。
5. **英文单商品按钮文案偏差（R286）**：`l_english` 下单商品着色按钮显示 `Good` 而非 `Single good`；为保护一期冻结构建 `27cefa0a…` 的同构建实机证据暂未重编，纳入下次 DLL 构建一并修正。
