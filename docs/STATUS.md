# 当前状态与下一步

[首页](../README.md) · [English README](../README.en.md) · [总计划](MASTER_PLAN.md) · [实测结果](RESULTS.md) · [验收规程](BENCHMARKING.md) · [更新记录](CHANGELOG.md)

**2026-12-30 · R302 · [v0.1](https://github.com/NoFires/victoria3-logistics-system/releases/tag/v0.1) · Victoria 3 1.15.3**

v0.1 玩家包已在原版 1.15.3 完成市场、筛选、州面板、地图、同档重载与短程模拟实测，进程正常退出。保持经济双关。第一版尚未完成验收，第二版冻结。

[v0.1 构建](ENGINE_RE_NOTES.md)修复过境运力闲置和扩建建议误导。收发、过境和海运容量回归已通过。市场与州共享报告，经济写入前校验世界和快照版本。安装会拒绝覆盖其他引导。部署前核对当前安装，避免影响 V3 Performance。

## 优先顺序

| 顺序 | 问题与证据 | 下一步与通过条件 |
|---|---|---|
| 1 | [新版首算开销](RESULTS.md#性能与代价)增加 12.8%，极端环网的分配优先级需复查。 | 用同一快照测量门约束比较次数，保持收发优先、余量复用和五因守恒。 |
| 2 | [价格恢复](RESULTS.md#经济写入与停写)仍有残差。3B 缺十年实测。 | 用独立副本追踪同州原版重算、实时销售占比、价格和铁路净利。先解释正常刷新周期与残差，禁止无依据的全州补写。 |
| 3 | [A25 性能](RESULTS.md#性能与缓存)未过。地图阶段三组增量超标，正式 Present 样本缺失。 | 分离原版面板、扩展轮询、线路提交成本。相同构建补齐六个可见窗口，每窗至少 65 秒，P95 增量 ≤ 2 ms，模拟降幅 ≤ 5%。 |
| 4 | A12 缺岸端，A24 设备恢复和跨档未验 | 用当前版本定位岸线选择依据。新档须采到新世界快照并完成提交，真实设备恢复须验证旧资源不复用。 |
| 5 | GORA 四模验机与最终主体不同，部分部署和改图只有隔离证据 | 用同一目标构建重验四模、改图、换装与回滚，逐项补齐 A01–A27。 |

## 最近交接

**R302** 完成文档与仓库规范整备（不改 `v0.1` 运行时二进制）：将 `docs/transport/STATUS.md` 迁移至本文件，新增 [archive 索引](archive/README.md)、重构中英文 README、统一 `docs/` 导航并修正文档口径差异，补充 `.gitattributes`、双语问题模板、`.gitignore` 与 `tools/check_docs.py`。后续源码与工程清理待办（尚未修改代码）：(1) 修复 `native/src/proxy.cpp` 中 `GetFileVersionInfoByHandle` 的 64 位参数截断缺陷，再实机验证与 V3 Performance 链式转发的共存；(2) 修复 `native/build.ps1` / `native/build_tests.ps1` 的 MSYS2 Python 遮蔽并参数化固定工具链/Steam 路径，将 `test_flow_shader.py` 接入全量回归；(3) 经用户确认后再清理 `native/third_party/` 冗余文件、历史遗留脚本及本地忽略目录。`v0.1` 实测范围见[结果](RESULTS.md)，历史见[更新记录](CHANGELOG.md)。
