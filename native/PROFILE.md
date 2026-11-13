# 目标二进制与偏移档案（Victoria 3 1.15.1）

- **唯一受支持可执行文件**：`victoria3.exe`（1.15.1 Ivan-Chai），`100,221,048 B`，SHA256 `fb4ec0698afd3d3b1a785926d57bd5d68c95a4afd04b56f6bd45abd7a5672b15`，PE ImageBase `0x140000000`。
- **精确门控位置**：运行时全部 RVA、序言字节签名与结构体偏移以 `native/src/offsets.h`、`native/src/game.cpp` 及各 `native_*.h` 头文件中的静态断言与机器码测试夹具为准；不在此文档重复抄录易过期的十六进制表。
- **版本迁移铁律**：游戏升级导致 EXE SHA256 变化时，DLL 自动停用全部原生钩子与经济写入；迁移新版本必须先在对应冻结 EXE 上完成 RTTI/指令流/交叉引用比对、机器码隔离 harness 与 `PROCESS_VM_READ` 只读探针核实后，方可更新 `offsets.h`。
