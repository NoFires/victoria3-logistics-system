# Freight 协作入口

1. 先读[贡献指南](docs/CONTRIBUTING.md)和[当前状态](docs/STATUS.md)。开工运行 `python tools\agent_preflight.py` 并登记共享 claim，收工释放。改源码或批量精简前先做仓库外备份。
2. 首次接管通读[总计划](docs/MASTER_PLAN.md)、[经济设计](docs/ECONOMY_DESIGN.md)与四份原文。实施前按[总计划 §2.4](docs/MASTER_PLAN.md#24-按主题重读)重读。第一版验收完成前冻结第二版。
3. 正式交互使用原版 UI，优先复用已验证的原版函数。可视化只读，国际原版与国内模型分账。经济写入默认双关，联机或身份不明拒写。未经验证的原生调用保持禁用。游戏运行时不部署、不强退。
4. 只改任务相关内容。先说清假设、步骤与验收办法。遇到矛盾暂停受影响的部分并澄清。修复先复现，新增校验覆盖异常，重构跑原回归。
5. 每个工作单元更新下方 §6 和[当前状态](docs/STATUS.md)。将可复用的结论、条件、复现和限制写回对应专题，历史变化归[更新记录](docs/CHANGELOG.md)。Markdown 使用 UTF-8 无 BOM，私有材料不入库。

## 6. 进度日志

只保留最近一次交接。**R302 · 2026-12-30 · v0.1** 重整中英文 README、文档导航与仓库规范：迁移[当前状态](docs/STATUS.md)、新增[档案说明](docs/archive/README.md)、双语问题模板、`.gitattributes` 与 `tools/check_docs.py`，修正文档口径差异并登记构建/共存后续项；不改 v0.1 二进制产物。1.15.3 默认只读基线仍为 R301 短程实测范围，见[验收范围](docs/RESULTS.md)和[下一步](docs/STATUS.md)。
