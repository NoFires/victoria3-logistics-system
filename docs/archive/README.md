# 历史档案说明

[首页](../../README.md) · [English README](../../README.en.md) · [总计划](../MASTER_PLAN.md) · [按主题重读](../MASTER_PLAN.md#24-按主题重读) · [贡献指南](../CONTRIBUTING.md)

> [!NOTE]
> `starter/` 子目录保存 **2026-09-04** 的原始英文 starter 交接包，仅作为历史需求与原生发现方法存档。为保持原始 `PACKAGE_MANIFEST.txt` 的 SHA-256 校验链完整，该目录内的五份文件按原样冻结，**不做修改**。

其中的相对路径、原型构建命令、颜色草案（如早期深红色输出）以及“不含原生实现”的描述仅反映交接当时的文本包状态，**不代表当前仓库结构、玩家安装步骤或文件删留依据**。

- 玩家安装、配置、兼容性与排障，请从[首页](../../README.md)开始。
- 开发者核对需求裁决与阶段目标，请先读[总计划](../MASTER_PLAN.md)，按需对照[总计划 §2.4](../MASTER_PLAN.md#24-按主题重读)重读对应原文。
- 现行构建、回归与发布检查步骤见[贡献指南](../CONTRIBUTING.md)。

## `starter/` 冻结文件清单

| 文件 | 原始用途 |
|---|---|
| [00_START_HERE.md](starter/00_START_HERE.md) | 2026-09-04 原始无源码交接概览与工具说明 |
| [01_IMPLEMENTATION_PROMPT.md](starter/01_IMPLEMENTATION_PROMPT.md) | 原始 CArrow + Dear ImGui 实现要求、线程所有权与性能边界 |
| [02_NATIVE_DISCOVERY.md](starter/02_NATIVE_DISCOVERY.md) | 基于 RTTI 与名称锚点的本地 PE 发现方法与非自动化边界 |
| [03_TESTING_AND_TROUBLESHOOTING.md](starter/03_TESTING_AND_TROUBLESHOOTING.md) | 原始分层验收矩阵、`DRAW PERF` 统计与已知故障症状表 |
| [PACKAGE_MANIFEST.txt](starter/PACKAGE_MANIFEST.txt) | 原始 13 文件文本包的 SHA-256 校验清单（仅描述当年交接包） |
