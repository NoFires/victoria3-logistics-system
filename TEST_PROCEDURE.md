# 构建、回归与实机验收规程

## 1. 离线统一回归（修改代码必跑，要求无 `victoria3.exe` 进程）

```powershell
python tools\agent_preflight.py
powershell -ExecutionPolicy Bypass -File native\build_tests.ps1
python -B tools\verify_embedded.py
python -B tools\test_native_gui.py
powershell -ExecutionPolicy Bypass -File tools\test_native_gui_runtime.ps1
python -B tools\test_flow_gpu.py
powershell -ExecutionPolicy Bypass -File tools\selftest.ps1
powershell -ExecutionPolicy Bypass -File tools\test_debug_default.ps1
```

- 新增原生模块或修复 Bug 必须先写出可复现失败的测试用例（先 FAIL 后 PASS），并将测试接入 `native\build_tests.ps1`。
- `build_tests.ps1` 包含 `test_freight_deploy.py` 实装校验；若游戏正在运行会被 `deploy.ps1` 安全守卫拦截拒绝。

## 2. 隔离桌面实机验收守则

- **不抢占用户桌面**：自动化实机测试必须在独立非输入桌面运行，仅允许 `PostMessage` / 受门控虚拟指针与渲染线程原子 BGRA 读回，严禁移动用户物理鼠标、抢占前台焦点或覆写玩家存档/设置。
- **会话卫生与五输入守恒**：启动前记录 `autosave_exit`、`pdx_settings`、`freight.ini`、`content_load.json`、`continue_game.json` 哈希，以 `WM_CLOSE` 正常退出（exit 0）后逐字节复核恢复；单场无人会话控制在短窗口内，观察超时先核对存活 PID 再继续观察，不盲目强杀重启。
- **同构建重绑门槛**：任何触发 `native\build.ps1` 更新 `freight.dll` 的改动，交付前须在同一新构建上重跑 A25 六臂三对（65s P95 增量 ≤2ms、模拟降幅 ≤5%）、20 轮面板重开零上传缓存及受影响的 UI/改图/生命周期矩阵。

## 3. 1.15.3 计时与兼容复核

- 正式 DLL 与实机目录比对 SHA256。原版与实际启用的 GORA UI+ 目录分开验收。可用 `tools/test_native_gui_runtime.ps1 -GoraFile <实际市场模板路径>` 校验精确的 1.4.9 文件、同长度篡改拒绝与自定义资源保护。
- 仅计时会话设置 `IRONROAD_FRAME_TIMING=1`。`python -B tools/frame_timing.py --log <单场日志> --start-qpc <起点> --end-qpc <终点> --require-seconds 65` 读取正式 Present 入口。增加 `--map-pass` 时独立读取地图绘制阶段，每帧仅取一次，不混入 Present。
- 独立桌面出现 DXGI 遮挡且只有测试性 Present 时，单列地图帧间隔和模拟速度，保留前台 Present 未验结论。禁止把两种时钟拼接、跨世界取样或将测试性 Present 当作显示帧。
