# 目标二进制与偏移档案（Victoria 3 1.15.0）

- **唯一受支持可执行文件**：`victoria3.exe`（1.15.0），SHA256 `473186e8d8deba993651e0ae4cf02a003b02f5accb99b096a6a0a8bd9506cbaa`，PE ImageBase `0x140000000`。
- **精确门控位置**：运行时全部 RVA、签名与结构体偏移以 `native/src/offsets.h`、`native/src/game.cpp` 及各 `native_*.h` 头文件中的静态断言与测试夹具为准；不在此文档重复抄录易过期的十六进制表。
- **版本迁移铁律**：游戏升级导致 EXE SHA256 变化时，DLL 自动停用全部原生钩子与经济写入；迁移新版本必须先在对应冻结 EXE 上完成静态交叉引用、机器码隔离 harness 与 `PROCESS_VM_READ` 只读探针核实后，方可更新 `offsets.h`。
