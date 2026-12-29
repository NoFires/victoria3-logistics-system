# Victoria 3 Logistics System

在《维多利亚 3》的原版面板里，从一件商品追到它经过的铁路、河流和港口。国际贸易使用游戏记录，国内货流由模型按州供需和可用路线分配。

**Windows x64 · Victoria 3 1.15.3 · [下载 v0.1](https://github.com/NoFires/victoria3-logistics-system/releases/download/v0.1/Victoria3-Logistics-System-v0.1-win64.zip)**　[安装与卸载](#安装与卸载) · [常见问题](docs/TROUBLESHOOTING.md) · [实测结果](docs/RESULTS.md) · [更新记录](docs/CHANGELOG.md)

> [!WARNING]
> 建议保留默认只读设置。实验性的价格影响和运力结算会改变经济。一次测试中，关闭两项 50 个游戏日后仍有 100 州的价格影响缓存与原版修正不一致。只用存档副本试验。

## 在游戏里看什么

| 想知道什么 | 在哪里看 | 怎么解读 |
|---|---|---|
| 煤炭从哪里进来 | 州 → 本地价格 → 点击煤炭行的「物流」→ 输入 | 绿色为输入，橙色为输出。切换海路和陆路可分段查看同一条路线。 |
| 哪些路最繁忙 | 市场 → 物流 → 热度 | 红色表示相对全市场货量较大。判断是否拥堵还要看接入度。 |
| 一类商品占了多少运输量 | 市场 → 物流 → 搜索或分类 | 贸易量卡跟随筛选，商品占比始终以全市场为分母。悬停只改变地图。 |
| 缺货时该查哪一环 | 悬停市场或州的「物流接入度」 | 分开看供需缺口、断路、海运、收发两端和过境容量。扩建铁路前先比较收发两端的剩余运力。 |

线宽按区段商品数量分八档。未满足需求不加宽。缺少岸线时只画能确定方向的部分，保留已知数量。`MU` 是已铺铁路的地图长度单位，`--` 表示数据不可用。详见[数据与地图图例](docs/ARCHITECTURE.md)。

## 安装与卸载

1. 在 [v0.1 发布页](https://github.com/NoFires/victoria3-logistics-system/releases/tag/v0.1) 选择 `win64.zip` 结尾的玩家包，完整解压。核对[适配版本与文件哈希](docs/ENGINE_RE_NOTES.md)。源码仓库不带 `dist`，从源码使用请先按[贡献指南](docs/CONTRIBUTING.md)构建。运行游戏无需 Python、额外启动器 Mod 或手工资源。
2. 关闭所有 Victoria 3 实例。检查游戏 `binaries` 中有无其他项目的 `version.dll`。**如果已装 V3 Performance 等同名引导，请先看[冲突与备份](docs/TROUBLESHOOTING.md#已有其他-versiondll)**。脚本遇到其他引导会停止安装。早期 `ironroad_arrow` 启动器 Mod 请先停用。
3. 在解压后含 `deploy.ps1` 和 `dist` 的目录运行下列命令。`$game` 指向包含 `binaries` 的游戏根目录，按实际 Steam 库修改。

```powershell
$game = "${env:ProgramFiles(x86)}\Steam\steamapps\common\Victoria 3"
powershell -ExecutionPolicy Bypass -File .\deploy.ps1 -GameRoot $game
```

正常启动游戏，打开市场查看「物流」。引导位于 `binaries\version.dll`，主体位于 `binaries\freight\freight.dll`。配置、日志、可编辑资源和缓存都在 `binaries\freight\`。

卸载时先退出游戏，在同一目录使用相同的 `$game`。脚本保留配置、日志和缓存，有可恢复的旧引导时将它放回。重装会沿用已有设置。

```powershell
powershell -ExecutionPolicy Bypass -File .\deploy.ps1 -GameRoot $game -Uninstall
```

## 经济选项与兼容性

在游戏关闭后编辑 `binaries\freight\freight.ini`。首次运行没有配置文件时使用默认值。要保持只读，请确认两项均为零。

```ini
economy_beta=0
economy_settle=0
```

`economy_beta` 控制价格影响，`economy_settle` 独立控制本地运力买单。联机或无法确认单机时拒绝经济写入。筛选、悬停、隐藏线路不会切换经济选项。详见[恢复默认值](docs/TROUBLESHOOTING.md#如何恢复只读)和[经济设计](docs/ECONOMY_DESIGN.md)。

原版界面已有 1.15.3 实机记录。GORA UI+ 兼容范围限目录挂载且市场模板精确匹配的 1.4.9，四模实测和最终构建的验证范围见[结果](docs/RESULTS.md)。其他界面覆盖、改图和新游戏版本需分别验证。

## 开发者指南

| 任务 | 入口 |
|---|---|
| 接手开发、复现已知问题 | [当前状态与优先级](docs/transport/STATUS.md) · [贡献、构建与测试](docs/CONTRIBUTING.md) |
| 核对产品要求和分工 | [总计划与原始需求](docs/MASTER_PLAN.md) · [模块和数据流](docs/ARCHITECTURE.md) |
| 修改接入度、运力和价格 | [经济模型与第二版范围](docs/ECONOMY_DESIGN.md) |
| 适配游戏版本、核对实测 | [引擎适配](docs/ENGINE_RE_NOTES.md) · [验收规程](docs/BENCHMARKING.md) · [结果与局限](docs/RESULTS.md) |

项目尚未选定许可证。[第三方声明](THIRD_PARTY_NOTICES.txt)与派生数据的发布检查见[贡献指南](docs/CONTRIBUTING.md#发布检查)。
