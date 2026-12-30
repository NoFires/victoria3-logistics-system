# 当前状态与下一步

**简体中文** | [English](en/STATUS.md) · [首页](../README.md) · [总计划](MASTER_PLAN.md) · [实测结果](RESULTS.md) · [验收规程](BENCHMARKING.md) · [更新记录](CHANGELOG.md)

**2026-12-30 · R303 · [v0.1.1](https://github.com/NoFires/victoria3-logistics-system/releases/tag/v0.1.1) · Victoria 3 1.15.3**

v0.1 归档玩家包已在原版 1.15.3 完成市场、筛选、州面板、地图、同档重载与短程模拟实测（当时 `v0.1` 默认双关），进程正常退出。主干自 R303 起默认开启单机物流经济（`economy_beta=1`、`economy_settle=1`，联机拒写）。第一版尚未完成全部验收，第二版冻结。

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

**R303** 全面对齐 `V3 performance improve` 规范（一键解压安装、Win64 CI 自动发版、`MITNC-1.1` 许可、`AGENTS.md` 与 `docs/en/` 双语文档），并将单机物流经济开关改为正式默认开启（`economy_beta=1`、`economy_settle=1`，非实验性，联机仍硬性拒写，支持在 `freight.ini` 或调试面板切回只读）：更新 `native/src/native_economy_write.h`、`native/src/overlay.cpp`、`native/test/economy_controls_tests.cpp`；修复 `native/src/proxy.cpp` 中 `GetFileVersionInfoByHandle` 的 64 位参数截断缺陷并在 `tools/test_freight_loader.py` 增加 `GetFileVersionInfoByHandle` 对等测试与 `version_orig.dll` 改名加载回归；为 `native/build.ps1` 补齐 `-Toolchain` / `V3_TOOLCHAIN` 自动发现、宿主 Python 捕获并移除冗余 32 位 `hde32.c`；新增根目录 `LICENSE`（`MITNC-1.1`）、全套 `docs/en/` 英文文档、`tools/package_release.py`、`tools/release_notes.py`、`tools/test_release_packaging.py` 与 `.github/workflows/release.yml`（推送 `v*` 标签自动编译并发布含 `version.dll` 与 `freight/` 的一键解压包与 `SHA256SUMS.txt`），精简 `AGENTS.md` 并同步更新中英文 README。未改本地 `dist/` 中已签发的 `v0.1` 二进制（新主干已通过离线构建与单测回归，待发新版本后实机复验默认开启经济与 V3 Performance 链式共存）。`v0.1` 实测范围见[结果](RESULTS.md)，历史见[更新记录](CHANGELOG.md)。
