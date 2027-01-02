# 贡献指南

**简体中文** | [English](en/CONTRIBUTING.md) · [首页](../README.md) · [当前状态](STATUS.md) · [总计划](MASTER_PLAN.md) · [架构](ARCHITECTURE.md) · [验收规程](BENCHMARKING.md)

从[当前状态](STATUS.md)选择问题，按[总计划 §2.4](MASTER_PLAN.md#24-按主题重读)核对需求。玩家安装、升级前注意事项和卸载见 [README](../README.md)。

## 工作区与备份

正式线为本地 `main`，以 `git status -sb`、`git log -1` 和 `git worktree list` 为准。一个迁移任务同时只允许一个活动工作区。历史 worktree 只读。以下命令都从仓库根目录运行，示例变量替换为本次会话和未占用轮次。

```powershell
$owner = '<会话 ID>'
$round = '<轮次号>'
python tools\agent_preflight.py
python tools\agent_preflight.py --claim '任务描述' --owner $owner --round $round
```

- 预检遇到上游落后、未知改动或他人的有效 claim，先查来源。`--allow-dirty` 仅用于接续自己的改动。不要强行释放他人登记。默认有效期 8 小时。
- 修改源码或批量精简前，在工作区外 `v3-analysis/checkpoints/<日期>-<主题>/before/` 备份受影响的原件，记录提交、相对路径和 SHA256。本机检查点位于仓库同级的 `v3-analysis`。部署前另存实际安装的两份 DLL、配置和哈希，回滚只用已核对的备份。
- 发现同一任务分叉时暂停相关改动、合并和部署，分别保存快照，按共同基线做三路比对。逐项比较同构建实机、完整回归、隔离夹具和静态证据，保留其他作者的工作。实验分支从本地 `main` 创建，用 `--allow-branch`，不得部署。合入前完成构建、回归、差异记录及用户确认。
- 先定验收标准，修复前用最小用例重现。新增原生测试接入 [build_tests.ps1](../native/build_tests.ps1)。仅修改相关文件，沿用已有接口和风格。未验证的 ABI、所有权或原生生命周期保持禁用。

## 构建环境

Windows x64、PowerShell、MSYS2 UCRT64 的 GCC/G++（C++20、windres）、Python 3.12。开发依赖见 [requirements.txt](../requirements.txt)，[离屏 GPU 测试](../tools/test_flow_gpu.py)还会导入 Pillow。

```powershell
python -m pip install -r requirements.txt Pillow
```

R312 起，[构建](../native/build.ps1)、[测试](../native/build_tests.ps1)、[离屏 GPU 测试](../tools/test_flow_gpu.py)、[加载器测试](../tools/test_freight_loader.py)与[原生 GUI 运行时测试](../tools/test_native_gui_runtime.ps1) 5 份脚本已全部清除个人路径，统一支持 `-Toolchain` / `V3_TOOLCHAIN` / `.local/toolchain.txt` / `PATH` / `C:\msys64\ucrt64\bin` 自动发现（`build_tests.ps1` 与 `test_native_gui_runtime.ps1` 亦支持 `-GameRoot` 与 `-Profile`，`build_tests.ps1` 另有 `-CoreOnly` 供 CI 复用）；`build.ps1`、`build_tests.ps1`、`test_native_gui_runtime.ps1` 均在前置 MSYS2 `PATH` 前捕获宿主 Python。`native/build.ps1` 支持兼容 PowerShell 5.1/7 的轻量进程池并行编译 `.c`/`.cpp`（并发 `2`–`8`）及可选 `ccache.exe`（`CCACHE_DISABLE=1` 关闭），`native/build_tests.ps1` 采用三阶段流程：并行 `-c` 编译唯一 `.o`（复用共享单元、统一 `-ffile-prefix-map` 并覆盖可选 `ccache.exe`）+ 并行链接 `.exe` + 严格按序执行测试（避免临时文件竞争）。`tools/check_docs.py` 同时扫描受追踪源码/脚本中的个人路径泄漏与贡献者黑名单词，`tools/agent_preflight.py` 已加 `.lock` 文件锁防并发竞态。手动调用 g++ 时只在本次进程把 UCRT64 的 `bin` 放到 PATH 前面，并先保存 `$python = (Get-Command python).Source` 避免误用 MSYS2 自带 Python。

| 输入 | 用途 |
|---|---|
| [native/src](../native/src) · [native/test](../native/test) | 运行时、纯模型、回归和只读探针 |
| [data](../data) | `heights.bin`、`positions.txt`、`provinces.bin`、`splines.bin`、`terrain_names.txt` 均参与打包 |
| [native/assets](../native/assets) · [native/third_party](../native/third_party) | GUI、着色器、ImGui、MinHook 与 V3MF 头文件（`native/third_party/v3mf/`），均需保留 |
| [tools](../tools) | 开发分析、生成、测试与验收工具，玩家运行时不调用 |

### `tools/` 脚本分类

仓库当前在 `tools/` 下维护 47 个脚本，按用途分为三类：

| 类别 | 数量 | 包含脚本与说明 |
|---|---:|---|
| 构建、测试与发布主线 | 33 | `package_runtime.py`、`make_arrow_colors.py`、`native_gui.py`、`verify_embedded.py`、`ironpe.py`、`native_profile.py`、`recovery_core.py`、`frame_timing.py`、`agent_preflight.py`、`ci_scope.py`（7 档 fail-closed CI 变更路径分流：`defer` / `docs` / `python`[含 `deploy.ps1`] / `core_tests` / `plugin`[仅 `v3mf_plugin.cpp`；`v3mf_plugin.h`、`native/third_party/v3mf/`、`v3mf_panel_adapter.{h,cpp}` 与纯模型头文件保持 `all`] / `standalone`[仅 `proxy.cpp`] / `all`，覆盖 PR 与 `push main`，`v*` tag 与 `workflow_dispatch` 始终全量）、`check_docs.py`（文档链接/编码/同步/源码路径泄漏与黑名单校验）、`package_release.py`（可复现原子 ZIP、纯标准库 PE64 COFF `IMAGE_FILE_DLL`/节数/`<=128 MiB`/RCDATA 校验、独立包 `SHA256SUMS.txt` 与 `--plugin` 专用 `SHA256SUMS-plugin.txt`、对齐 V3MF `v0.6.0` / PR #39–#40 的 5 项能力 `hook,gfx,config,content,gui` 双清单门控、支持 `--framework-dir`、独立 `--check-sdk-headers --v3mf-sdk <path>` 校验 22 份镜像头 SHA-256 及 `--plugin --v3mf-sdk` 联动 `v3mf_build.py --check-plugin`）、`release_notes.py`（按 `CHANGELOG.md` 生成双语 Release 正文，保持 4 位置参兼容 `check_docs.py` 并新增可选 `--plugin-archive` 覆盖双包说明）、`selftest.ps1`、`test_debug_default.ps1`、`verify_native_profile.py`（含 `GameIsMultiplayer` 校验），以及 17 项回归脚本（`test_ci_scope.py`、`test_recovery_core.py`、`test_frame_timing.py`、`test_frame_timing_runtime.ps1`、`test_native_trade_selector.py`、`test_native_sort_abi.py`、`test_native_world_hub.py`、`test_splines.py`、`test_flow_gpu.py`、`test_flow_shader.py`、`test_freight_loader.py`、`test_freight_deploy.py`、`test_release_packaging.py`、`test_native_gui.py`、`test_native_gui_archive.py`、`test_native_gui_runtime.ps1`、`test_helpers.py`）。R312 起 `test_flow_shader.py`、`test_helpers.py` 与 `test_native_gui.py` 在 `-Offline` 与完整回归中均运行；`.github/workflows/release.yml` 经 `tools/ci_scope.py` 分流（PR 与 `push main` 按档跳过无关 Win64 作业，`v*` tag 与 `workflow_dispatch` 全量执行），将重型 Win64 构建拆为 3 路并行作业（`win64_standalone`、`win64_plugin`、`win64_core_tests`，均接入 `ccache` 缓存并在 PR 只读恢复、`push` 分支/标签写回），通过 `win64-gate` 白名单汇聚稳定检查名 `Win64 Release Build`，`publish` 作业同步核验并上传独立包与插件双包。 |
| 开发数据生成与分析辅助 | 9 | `gen_positions.py`、`gen_provinces.py`、`gen_splines.py`、`verify_data.py`（地图数据生成与离线核验）；`discover_local.py`（只读 PE 发现）；`analyze_log.py`、`calibrate.py`、`summarize_draw_log.py`、`test_route.py`（日志摘要、高度校准与省图路由诊断）。 |
| 历史 starter 与 1.13 遗留 | 5 | `audit_bundle.py`、`make_arrow_asset.py`、`render_model.py`（原 [starter 清单](archive/starter/PACKAGE_MANIFEST.txt)遗留；后两者仍由 `test_helpers.py` 测试，未解耦前勿删）；`Update-ModLoad.ps1`、`test_mod_load.py`（早期 1.13 播放集启用器及其单测，已被免播放集 VFS 挂载取代）。 |

## 试编与回归

默认目标为 1.15.3。游戏运行期间可做离线工作，不动安装目录。仅跑测试可跳过第一条试编命令。

```powershell
powershell -ExecutionPolicy Bypass -File native\build.ps1 -Offline
powershell -ExecutionPolicy Bypass -File native\build.ps1 -Offline -Plugin
powershell -ExecutionPolicy Bypass -File native\build_tests.ps1 -Offline
# 下一期目录切换演练（零源码修改，仅切目录参数）
powershell -ExecutionPolicy Bypass -File native\build.ps1 -Offline -Plugin -FrameworkDirName V3ModFramework
python -B tools\package_release.py --plugin --framework-dir V3ModFramework --tag v0.1.2-dev --dist-dir native\build\offline-1.15.3\dist-plugin --output-dir native\build\offline-1.15.3\release_out_v3mf
```

试编输出到 `native/build/offline-1.15.3/dist/`（加 `-Plugin` 输出 `native/build/offline-1.15.3/dist-plugin/<FrameworkDirName>/plugins/v3_freight/`，默认 `V3Performance`，支持可选 `-V3mfSdk <path>` 校验 22 份头并联动 `v3mf_build.py --check-plugin`），离线测试输出到 `native/build/tests/offline-1.15.3/`（`build_tests.ps1` Bucket A 含 `test_economy_v2_model`、Bucket D 含 `test_warehouse_model`、Bucket E 含 `v3mf_panel_adapter_tests`），部分工具共用 `native/build/tests/`。V3MF v2 插件版对齐 `V3Performance` `v0.6.0` / PR #39–#40 双清单契约：`min_api_version=2`、`early_init=true`（`V3MF_FLAG_EARLY_INIT=4`）、`require_build=true`（`V3MF_FLAG_REQUIRE_BUILD=1`）、`capabilities=["hook","gfx","config","content","gui"]`（PE 字符串 `"hook,gfx,config,content,gui"`）、`optional_dependencies=["v3_memory","v3_simulation","v3_rendering","v3mf-overlay"]`，以及 `dependencies`/`optional_dependencies` 各 `<= 16` 且无自依赖。`v3_freight.dll` 仍通过 `LOAD_LIBRARY_SEARCH_SYSTEM32` 动态加载 `d3d11.dll`、`D3DCOMPILER_47.dll`、`dwmapi.dll`（0 静态图形导入、0 禁止运行库），同时 `package_release.py --plugin` 已对齐 `v0.6.0` 双清单 5 项能力门控与 PE COFF 校验，并支持 `--check-sdk-headers --v3mf-sdk <path>` 校核 22 份镜像头文件及 `--v3mf-sdk <path>` 联动 `<v3mf_sdk>/tools/v3mf_build.py --check-plugin`（`<path>` 须指向包含 `tools/v3mf_build.py` 的框架子目录，例如 `<V3Perf>/src/framework`）。可编辑资源（`assets/`、`native-gui/`、`data/`、`EDITING_RESOURCES.txt` 与 `*.zip`）经 `api->plugin_dir_utf8()` 落于插件目录，检查点直落 `<pluginDir>/state/<world_key>/`，首次启动只读无损迁移旧 `binaries\freight\`（写 `.legacy_migrated` 不改旧目录）并在 `V3MF_EVENT_PLUGINS_LOADED` 经 `.v3mf_config_seeded` 无损播种 `v3mf.config.v1` 10 项设置并延迟挂载可选 `v3mf.panel.v1`。独立过渡版 `version.dll + freight/freight.dll` 继续保留。

- **离线与实机验证边界**：无 MSYS2 UCRT64 工具链时，本机可运行纯 Python 门禁（`tools/check_docs.py`、`tools/test_release_packaging.py`、`tools/test_ci_scope.py`、`tools/test_freight_deploy.py` 等）及便携 Zig Clang / MSVC 2022 离线 C++ 单测；完整 UCRT64 `native/build.ps1`、`native/build_tests.ps1` 及真实 DLL 的 `v3mf_build.py --check-plugin` / `v3mf_manager.py doctor`（D004）交叉门禁需在 MSYS2 UCRT64 或 Win64 CI 环境执行；两阶段启动实际耗时、`MountData`/VFS 时序、与 `v3mf-overlay` 同屏共存及 A01–A27 联验尚未实机运行。
- 离线测试跳过部署和 DLL 运行时套件，1.15.3 仍需对应 EXE、原版 GUI 和纹理。两脚本均接受 `-Profile 1.15.1`。旧版离线模式跳过精确 EXE 验证。

正式构建和完整回归按以下顺序逐条运行，出错先定位。**完整回归、自测、安装和卸载前关闭所有游戏实例**，不要为了测试结束玩家进程。

```powershell
powershell -ExecutionPolicy Bypass -File native\build.ps1
powershell -ExecutionPolicy Bypass -File native\build_tests.ps1
python -B tools\verify_embedded.py
powershell -ExecutionPolicy Bypass -File tools\selftest.ps1
powershell -ExecutionPolicy Bypass -File tools\test_debug_default.ps1
```

- 两个版本的正式构建都写根目录 `dist/version.dll` 和 `dist/freight/freight.dll`。`native/build/` 可重建，清理后必须完整编译。`-ResourcesOnly` 要求已有且未过期的目标文件。
- 完整回归包含[临时目录安装测试](../tools/test_freight_deploy.py)。存在正式主体时才执行 DLL 运行时检查，包括 GUI、加载器、计时和隔离桌面读回。必须核对实际执行的测试段，不能从退出码推断已安装到游戏。
- 更换交付 DLL 后，按[验收规程](BENCHMARKING.md)用同一构建重测，保留失败和未测项。部署只用 [deploy.ps1](../deploy.ps1)（独立版默认，插件版传 `-Plugin [-FrameworkDirName V3Performance|V3ModFramework]`，仅事务替换/卸载 4 受管发行文件并保留用户配置、资源、`.legacy_migrated`、`.v3mf_config_seeded`、`state/` 与日志，绝不触碰宿主 `version.dll` 与其他插件），确认安装与实测文件哈希一致。

## 记录与交接

| 要记录的问题 | 唯一维护位置 |
|---|---|
| 现在优先做什么、卡在哪里 | [状态与下一步](STATUS.md) |
| 哪些是需求、哪些还未立项 | [总计划](MASTER_PLAN.md) · [经济设计](ECONOMY_DESIGN.md) · [经济 v2 路线图](ECONOMY_ROADMAP_V2.md) · [仓储设计](WAREHOUSE_DESIGN.md) |
| 实现在哪里、适用哪个构建 | [架构](ARCHITECTURE.md) · [引擎适配](ENGINE_RE_NOTES.md) |
| 如何复测、实际测到了什么 | [验收规程](BENCHMARKING.md) · [实测结果](RESULTS.md) |
| 玩家会遇到什么、版本改了什么 | [排障](TROUBLESHOOTING.md) · [更新记录](CHANGELOG.md) |

优先更新已有条目，交代条件、反例、验证方法和限制。交接状态统一更新在[当前状态](STATUS.md)，协作约定见 [AGENTS.md](../AGENTS.md)，避免重复追加逐轮操作过程。中文文档为主源，英文指南（[docs/en/](en/CONTRIBUTING.md) 与 [README.en.md](../README.en.md)）按需同步受影响页面。Markdown 使用 UTF-8 无 BOM 与 LF 换行。运行 `python -B tools\check_docs.py` 检查相对链接、标题锚点、双语互链、编码换行、隐私路径及源码关键值同步，再运行 `git diff --check`。按任务范围本地提交，远程推送遵照用户指示。交接或退出前释放登记。

```powershell
python tools\agent_preflight.py --release --owner $owner
```

## 发布检查

- 源码提交不含 `dist/`、`native/build/`、`release_out/`、`.local/`、游戏 EXE、存档、原始日志、转储、个人信息或私有分析资料。不要直接打包整个工作目录。
- 本项目源码采用 **MIT + No Capture License（`MITNC-1.1`）**，详见 [LICENSE](../LICENSE)；核对[第三方声明](../THIRD_PARTY_NOTICES.txt)与派生数据、界面和着色器的范围。标准一键解压独立过渡包通过 `python -B tools\package_release.py --tag <tag>` 生成，仅收录根目录 `version.dll`、`freight/freight.dll`、`freight/LICENSE` 与 `freight/THIRD_PARTY_NOTICES.txt` 以及配套 `SHA256SUMS.txt`；V3ModFramework v2 插件包通过 `python -B tools\package_release.py --plugin --tag <tag> [--framework-dir V3Performance|V3ModFramework] [--v3mf-sdk <path>]` 生成（`--v3mf-sdk` 须指向包含 `tools/v3mf_build.py` 的框架子目录，例如 `<V3Perf>/src/framework`），收录 `<FrameworkDir>/plugins/v3_freight/{v3_freight.dll, plugin.json, LICENSE, THIRD_PARTY_NOTICES.txt}` 以及独立校验单 `SHA256SUMS-plugin.txt`（避免与独立包 `SHA256SUMS.txt` 撞名覆盖），执行 `v0.6.0` `gfx` 双清单能力门控、禁止动态运行库拦截、无转发导出、`min_api_version`/`early_init`/`require_build`/`game_builds`/依赖上限与磁盘 `v3mf_plugin_manifest` 一致性校验。`.github/workflows/release.yml` 在推送 `v*` 标签时自动构建、核验双包并调用 `tools/release_notes.py --plugin-archive` 双包上传 Release（链接时去除调试信息）。推送 `v*` 标签前先在 `docs/CHANGELOG.md` 添加对应条目并通过 `python -B tools\check_docs.py --tag <tag>`。
- 玩家交付物只需两份 DLL。附上适配版本、SHA256、安装和恢复办法、默认经济设置与实测限制。原始 starter 清单只描述当时的文本包，不用于判断当前文件可否删除。
