# Freight 协作入口

1. 先读[贡献指南](docs/CONTRIBUTING.md)和[当前状态](docs/transport/STATUS.md)。开工运行 `python tools\agent_preflight.py` 并登记共享 claim，收工释放。改源码或批量精简前先做仓库外备份。
2. 首次接管通读[总计划](docs/MASTER_PLAN.md)、[经济设计](docs/ECONOMY_DESIGN.md)与四份原文。实施前按[总计划 §2.4](docs/MASTER_PLAN.md#24-按主题重读)重读。第一版验收完成前冻结第二版。
3. 正式交互使用原版 UI，优先复用已验证的原版函数。可视化只读，国际原版与国内模型分账。经济写入默认双关，联机或身份不明拒写。未经验证的原生调用保持禁用。游戏运行时不部署、不强退。
4. 只改任务相关内容。先说清假设、步骤与验收办法。遇到矛盾暂停受影响的部分并澄清。修复先复现，新增校验覆盖异常，重构跑原回归。
5. 每个工作单元更新下方 §6 和[当前状态](docs/transport/STATUS.md)。将可复用的结论、条件、复现和限制写回对应专题，历史变化归[更新记录](docs/CHANGELOG.md)。Markdown 使用 UTF-8 无 BOM，私有材料不入库。

## 6. 进度日志

只保留最近一次交接。**R301 · 2026-12-30 · v0.1** 修复运力分配、双语提示、过期计划与启动安全问题。1.15.3 默认只读，旧版实测与本版分开。见[验收范围](docs/RESULTS.md)和[下一步](docs/transport/STATUS.md)。
