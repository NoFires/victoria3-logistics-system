# 引擎适配与构建身份

**简体中文** | [English](en/ENGINE_RE_NOTES.md) · [首页](../README.md) · [数据流](ARCHITECTURE.md) · [实测范围](RESULTS.md) · [当前状态](STATUS.md)

## 1.15.3 交付基线

Windows x64。前两份 DLL 为 [v0.1 发布包](https://github.com/NoFires/victoria3-logistics-system/releases/tag/v0.1)中的文件，随后两行为 R299 实测历史基线。已发布的 [v0.1.1](https://github.com/NoFires/victoria3-logistics-system/releases/tag/v0.1.1)（`b4fa29d`）为 CI 一键解压包（含 `proxy.cpp` 64 位截断修复与默认开启单机经济），在 [RESULTS.md](RESULTS.md) 中无独立实机章节；未发布主干 R305/R309/R310/R311 实测主体 SHA-256 依次为 `42ca3742…` / `ffcd036c…` / `8cf058d7…` / `ae6f2ed5…`（完整哈希见[实测结果](RESULTS.md)）；R312 尚待全量构建链接与同构建实机重绑。每份主体只匹配一个目标构建，重新编译后另记哈希。工作区产物、安装目录和进程实际加载的模块要分别核对。

| 文件 | 字节 | SHA256 |
|---|---:|---|
| `victoria3.exe` | 100,431,480 | `e7fe351a1428a6fc402c3c3369e682671a3483c76cebc1969df50c84e8056a25` |
| `dist/version.dll` | 488,784 | `66f011d32fd62dfb3cb1b86032bce779e01bcbc3ebbdd60cb98c49e06b4828f1` |
| `dist/freight/freight.dll` | 9,977,679 | `c4ed6bf6cf5d568123bad18ef5d3dcb5ce7d84b2d892d9a1ec14cd3d198b62a3` |
| R299 `dist/version.dll` | 781,109 | `32a1d87ce8ae310e05f12b70c4d4f3695847f818ca5ca577fceeff6eeeac63a0` |
| R299 `dist/freight/freight.dll` | 55,349,751 | `f4fc0cae4e49fafaae08b85e08773615b573e29088e6e68c78b904e94d55b942` |

在项目根目录核对默认 Steam 位置，其他库先替换 `$bin`。下列命令只读。

```powershell
$bin = "${env:ProgramFiles(x86)}\Steam\steamapps\common\Victoria 3\binaries"
Get-FileHash -Algorithm SHA256 -LiteralPath "$bin\victoria3.exe", '.\dist\version.dll', '.\dist\freight\freight.dll'
Get-Process -Name victoria3 -ErrorAction SilentlyContinue | Select-Object Id, Path
```

旧版 `-Profile 1.15.1` 适用 EXE 为 100,221,048 字节，SHA256 为 `fb4ec0698afd3d3b1a785926d57bd5d68c95a4afd04b56f6bd45abd7a5672b15`。该版本的偏移、界面模板、贸易校验和验收结果均独立。

## 能力边界

| 环节 | 已知条件与失败处理 |
|---|---|
| 引导与日志 | [proxy.cpp](../native/src/proxy.cpp)从自身目录加载主体。检查导出和 `loader.log`。主体缺失或损坏应保留系统导出，避免启动时弹出映像错误。 |
| 版本与挂载 | [profile.h](../native/src/profile.h)、[offsets.h](../native/src/offsets.h)、[game.cpp](../native/src/game.cpp)维护版本选择、签名和运行身份。身份不匹配时关闭版本相关调用及经济写入。日志、资源准备或图形层初始化不能证明版本已通过。 |
| 资源保护 | [editable_resources.h](../native/src/editable_resources.h)维护玩家编辑和默认副本。配置与缓存采用临时文件和原子替换。检查版本键、内容哈希、读写失败和损坏缓存，禁止改写原版 GUI 或绕过 VFS 冻结。 |
| 原版与 GORA | [embedded_assets.cpp](../native/src/embedded_assets.cpp)读取实际挂载目录，[native_gui.cpp](../native/src/native_gui.cpp)核对 1.15.3 原版模板、GORA 1.4.9 文件内容及用户编辑。精确匹配才派生单文件兼容包。 |
| 读取窗口 | 命令完成作用域内复制，复核完整句柄、世界、商品表、航运和图身份。条件 yield 无法证明任务已全部结束。合并相邻读取仍要逐段复核，一旦变化整批丢弃。 |
| 国际贸易 | 1.15.3 采用逐州明细和含对方国家的原版选路。不能沿用 1.15.1 的独立出口总表校验。只有键一致也不能认定数量字段等价。无原生回调的离线回放应单列未选路。 |
| 海陆接续 | 无 key 陆段需当前引用见证。区分已建铁路、港口接入和非港口角色。海区成员关系不能单独定向。缺本州 `portTransfers` 时保留可核实片段和数量，不补造岸线。 |
| 经济写入 | [写入检查](../native/src/native_economy_write.h)核对场景阶段、原生世界、机器状态、州句柄，并通过 `kRvaGameIsMultiplayer`（`1.15.3` 为 `0x05C9D6D0`，`1.15.1` 置 `0` compile-time fail-closed；`verify_native_profile.py` 校验 `GameIsMultiplayer` `0x2038B70` 精确 3 指令与 `.data` 边界）检查完整联机标志。字段不明时拒写。缓存写入使用 `std::atomic_ref<int64_t>`，配置变更使旧计划失效，实际恢复要跟踪原版重算。 |

### 1.15.3 国内报价与原生价格

以下为本页基线的静态证据，地址均为 RVA。`0xDAECF0` 的逐商品循环在 `0xDAEE3E` 以州和商品构造计价上下文，在 `0xDAEE50` 取得终价，再通过 `0x148AAB0` 把结果交给州市场数据 `+0x9D0` 的计数器，对应州 `+0x9E8`。`0xDACDD0` 更新的是接入和权重。只修改后者无法独立给商品定价。

`0xC8DA50` 使用商品 `+0x44` 的有符号 16 位基价，非正值按 1，`+0x40` 的位 `0x04` 走固定价分支。`0xC8CED0` 对本地专属商品返回零混价权重，其他商品读取计价上下文 `+0x60/+0x68`。优化补丁的投资估价也会构造这个上下文，且可跳过原生初始化。核对投资增量时须同时对照原版与优化路径。

[独立报价](ECONOMY_PROPOSAL.md#在游戏里查看独立报价)只使用已复制数据，不调用或改写以上入口。供需曲线使用默认参数，未复制额外限价分支。缓存值无法标识同一批交易的付款人与收款人，不构成扣款依据。

### GUI 变量桥接（D17/D18）

[变量探针](../native/src/variable_probe.h)先验证 getter、条目布局、键与线程。调试探针须显式开启。正式查询只取所需键，哈希相同还要比对完整键。写入界面文本前另验 setter、字符串分配与对象寿命。早期在地图加载时从 Present 线程写变量曾导致游戏退出。保持界面线程所有权，失败关闭相关绑定。界面动作不能伪造数值或反馈到分配器。

### CArrow 与设备寿命

- 独立核对构造、类型注册、对象大小和对齐、路径点与上下文、分配器、容量、缓冲替换及释放责任。拒绝非法计数、非有限坐标、退化路径或过期世界。点和上下文存储必须覆盖原生引用期。
- 基类可能没有启用逐对象常量上传。对照军队与补给类型验证虚表槽，重复空实现不能靠第一次命中。必要适配局限于已验证的逐对象副本。禁止修改共享表、原地重构已注册对象或调用未证实的析构。
- 在原生 pass 消费前使用本次调用的完整上下文。追加时漏传上下文曾导致崩溃。保留原参数与原函数，防递归，每帧目标 pass 去重，禁止在 Present 重复提交或复用旧上下文。
- 世界重载、回主菜单、尺寸变化、设备丢失和关闭分别验证。清空视图只停止所属提交，不能直接释放仍被引擎引用的槽位。更换 DLL 需先关游戏。

## 版本迁移

1. 记录 EXE、模板、双 DLL、地图与模组组合。按[总计划](MASTER_PLAN.md#24-按主题重读)核对原始发现链。静态候选只用于进一步验证，禁止按第一个命中取值或复用其他版本地址。
2. 从目标版本的类型信息、调用者和交叉引用独立核对参数、返回值、线程、生命周期和拒绝条件。地址表以当前源码为准。私有分析证据留在仓库外。
3. 运行静态身份核验，再按[回归入口](CONTRIBUTING.md#试编与回归)分别验证排序、交易方选路、枢纽隔离夹具。未知调用保持禁用。

```powershell
python -B tools\verify_native_profile.py --profile 1.15.3
```

4. 仅在授权且暂停的游戏副本上使用只读探针。[面板探针](../native/test/live_panel_probe.cpp)核对州和市场字段，[航运探针](../native/test/live_shipping_probe.cpp)可用 `--world-trade <商品数> --port-access`。这些实时探针独立于统一离线回归。
5. 再验证加载、单线、面板、不同世界与设备的重建和同构建性能。每一步的条件见[验收规程](BENCHMARKING.md)。
