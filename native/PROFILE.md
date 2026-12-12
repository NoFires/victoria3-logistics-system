# 目标二进制与偏移档案

- **默认 1.15.3**。Windows x64 `victoria3.exe`，100,431,480 B，SHA256 `e7fe351a1428a6fc402c3c3369e682671a3483c76cebc1969df50c84e8056a25`。一份 DLL 只匹配一个构建。
- **历史 1.15.1**。显式 `-Profile 1.15.1`，100,221,048 B，SHA256 `fb4ec0698afd3d3b1a785926d57bd5d68c95a4afd04b56f6bd45abd7a5672b15`。本次无旧版 EXE，只验证了相应离线夹具。
- **复核**。运行 `python -B tools/verify_native_profile.py --profile 1.15.3` 验证 EXE、25 + 6 个签名、10 个 RTTI 与箭头、面板和挂载调用点。排序、国家选路与枢纽隔离夹具见 `native/build_tests.ps1`。实际生命周期和显示验收另见 [STATUS](../docs/transport/STATUS.md)。
- **新版差异**。国际明细使用逐州的原始 1e5 整数，多候选择路含交易方国家参数。1.15.3 不再有旧版独立出口汇总表。未验证的历史诊断保持关闭。
- **精确门控位置**：运行时全部 RVA、序言字节签名与结构体偏移以 `native/src/offsets.h`、`native/src/game.cpp` 及各 `native_*.h` 头文件中的静态断言与机器码测试夹具为准；不在此文档重复抄录易过期的十六进制表。
- **版本迁移铁律**：游戏升级导致 EXE SHA256 变化时，DLL 自动停用全部原生钩子与经济写入；迁移新版本必须先在对应冻结 EXE 上完成 RTTI/指令流/交叉引用比对、机器码隔离 harness 与 `PROCESS_VM_READ` 只读探针核实后，方可更新 `offsets.h`。
