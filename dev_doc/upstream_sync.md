# 上游更新：提醒、批准、候选构建

Fork：<https://github.com/Elon-Smith/sms_forwarding>。默认分支 `codex/upstream-dual-modem` 保存双模组工程；`master` 是批准过的上游源码对照。`origin` 为本 Fork，`upstream` 为 `MineSunshineone/sms_forwarding`。固定 SDK 5.5.5，不自动合并 PR、发布稳定版或访问设备。

初次配置验证见 [2026-10-18 验证记录](upstream_sync_validation_20261018.md)。

每次同步同时执行[离线回归与修复维护流程](regression_and_upstream_fixes.md)：逐项判定修复需要保留、已由上游修复或需重新适配，并更新功能矩阵。已有阻断项不得通过删除测试、标记预期失败或跳过 SDK 检查来解除。2026-10-18 的 RG-005 暂缓修复，候选检查预期失败。

## 当前版本与回退

2026-12-11 手动同步上游 1.1.8 前的回退标签为 `codex/dual-before-sync-1.1.8-20261211`（提交 `3b25913`）。更早的同步配置前回退标签为 `codex/dual-idf555-before-sync-20261018`，提交 `30af225867f643b1bc832e3b1be9a1c741850610`。硬件验收仍未完成。工作区外保留经验证的 Git bundle、当时固件和 SHA-256 清单；原始日志、号码、凭据、Flash 备份不上传。

需要回退源码时，从该标签建立新分支；不强制覆盖工作分支。固件回退必须另行确认设备、分区和配置兼容性，本流程不执行烧录。旧本地工程仍保留，不从其导入代码或配置。

## 日常操作

1. [检查上游更新](https://github.com/Elon-Smith/sms_forwarding/actions/workflows/upstream-check.yml)每天约 09:17（UTC+8）运行，也可以点击 **Run workflow**。无更新时只记录成功摘要；有更新时创建并分配给仓库所有者的 `upstream-sync` Issue。通知遵循 GitHub 账号的通知设置。
2. 阅读 Issue 中的提交范围与变更。决定同步后打开 [批准同步并构建](https://github.com/Elon-Smith/sms_forwarding/actions/workflows/upstream-approve.yml)，分支保留默认双模组分支，填写 Issue 编号和提醒中的完整 40 位上游 SHA，再点击 **Run workflow**。
3. 批准仅适用于提醒中的上游和双模组基线。基线变化会使旧提醒失效并重新检查；新上游提交不会被偷偷包含。仅 `Elon-Smith` 可以批准或重跑此流程。
4. 无冲突时创建草稿 PR，运行回归与原生构建。成功后 PR 转为可审核；失败保持草稿，日志链接写回 PR/Issue。同一请求重复批准不会重复创建或构建。需要重试失败构建时使用原 Actions 运行的 **Re-run failed jobs**；需要修改候选代码时应人工复查并手动构建确切的新 SHA，原结果不会自动认定新代码通过。
5. 在关联 Actions 运行的 **Artifacts** 下载候选包。保留 30 天，名称包含上游 SHA 和源码 SHA。通过代码审核和必要实机检查后，再人工合并 PR、决定是否 OTA。创建候选不表示设备验收通过。

## 冲突和兼容边界

正常 Git merge 保留双方历史；不使用强制覆盖、不自动选择 ours/theirs。文本冲突、上游历史改写，以及流水线、同步/打包/审计脚本、SDK 补丁、CMake、默认 sdkconfig、分区表的变化，均停止自动处理并在 Issue 列明原因。即使 Git 能合并这些文件，也需要人工适配；不静默丢弃上游改动。主分支保持不变，不产生候选固件。

上游采用 6.x 的新接口也可能使 5.5.5 编译失败。这时调整兼容代码，而不是安装 6.x 绕过检查。完成适配需记录新的基线，再使用新提醒批准。

`upstream.lock.json` 是当前已合入上游的唯一机器可读来源：仓库、分支、完整提交 SHA 和固定 SDK。仅准备成功的合并提交更新其 SHA；打包校验该 SHA 是当前源码祖先。候选分支、上游对照 `master` 更新不等于双模组主分支已合并。

## 构建与权限

本机 SDK 入口为 `C:\esp\v5.5.5\esp-idf`，通过 `IDF_PATH` 或 `-IdfPath` 指定；脚本不写死本机盘符。仍应用现有仓库管理的 5.5.5 补丁。CI 使用 `espressif/idf:v5.5.5`，验证 SDK 提交、工具链、补丁、源文件路径、网页资源、镜像标识和 OTA 容量。

候选构建任务只有读取权限且不持久化 checkout 凭据。创建分支/PR、发送状态通知使用独立任务，只执行默认分支的控制脚本，不运行候选代码；不需要个人访问令牌或设备凭据。构建结果由批准工作流直接调用复用流程取得，不依赖机器人 PR 是否自动触发第二次 CI。

产物包括完整首次安装包、OTA 包、源码清单、环境审计和 SHA-256。`hardware_acceptance` 保持 false。首次安装包会覆盖业务配置；日常 OTA 使用 `ota.bin`，不能将完整包当成 OTA 上传。

## 定时任务检查

GitHub 定时任务可能延迟；公开仓库连续 60 天无活动时可能自动停用。可到“检查上游更新”页面查看最近运行时间、重新启用或手动运行。Fork 的 Actions、Issues 和工作流创建 PR 权限必须开启；不要将默认分支改回未包含本流程的 `master`。

本流程的定时检测不依赖本机或 Codex 在线。暂停更新提醒可在 Actions 禁用“检查上游更新”，不会修改源码或设备。

## 长期同步策略

收到 `upstream-sync` 提醒后一周内分诊，打开提醒里的 compare 链接，二选一：

- **自动路径**：没有碰到 `tools/upstream_sync.py` 的 PROTECTED 文件，也没有与下文“本地分叉清单”冲突时，按上面的“日常操作”在 Actions 中批准，由流程生成草稿 PR 和候选包。
- **手动路径**：碰到保护文件（构建、CI、SDK 补丁、分区、`sdkconfig.defaults`）、存在冲突，或上游引入 SDK / 分区 / 存储格式变化时，按下一节在本地处理。

不向上游回馈修复（2026-12-11 用户决定）。本地修复每次同步时都要按台账逐项判定。

### 手动同步路径

1. 在当前双模组 HEAD 上打回退标签 `codex/dual-before-sync-<版本>-<日期>`，然后 `git fetch upstream`。
2. 从 HEAD 建 `codex/sync-upstream-<版本>`，执行 `git -c merge.conflictstyle=diff3 merge --no-ff --no-commit <获准 SHA>`。不使用 ours/theirs 自动选择。
3. 按模块解决冲突，顺序是：构建与配置 → 只有上游改动的组件 → 双方都改过的组件 → 网页 → 测试。`code/web_assets.cpp` 不手工合并，用 `python tools/build_web_assets.py` 重新生成。
4. **重点检查自动合并的部分**：上游按 IDF 6.x 开发，可能删除 `ESP_IDF_VERSION < 6` 分支（2026-12-11 删过 SMTP 的 `ctr_drbg`）。合并后先 `grep ESP_IDF_VERSION`，再和 HEAD 比对。
5. 上游新增的单卡接口调用（无卡号的 `idf_*` 重载固定指向 SIM1），必须改成显式传卡号。
6. 接入上游新测试（`tools/test_all.py`），按台账逐项判定 RG 项；全量回归在 SDK 阶段必须零跳过。
7. 用独立 5.5.5 SDK 做诊断构建并审计，检查 OTA 槽余量。
8. 更新 `upstream.lock.json`、台账和本文件的分叉清单，按模块提交。
9. 推送、开 PR、在提醒 Issue 留言或关闭它，都要先经用户确认。

### 本地分叉清单（合并时对照）

| 区域 | 本地改动 | 理由 |
| --- | --- | --- |
| `components/idf_board` | 双卡引脚表、编译期校验、C3 专用 | 两路 UART；UART0 归 SIM2 |
| `main/Kconfig.projbuild`、`sdkconfig.defaults.esp32c3` | 新增 `SMS_MODEM2_*` | 上游只有单模组引脚 |
| `sdkconfig.defaults`、`CMakeLists.txt` | USB Serial/JTAG 控制台、IRAM/flash 放置、5.5.5 版本检查、项目名 `sms_forwarding_dual` | 双 UART 与固定 SDK |
| `tools/idf.ps1`、`.github/workflows/*` | `build/idf5.5.5`、`--no-ccache`、候选构建与批准流程 | 固定 5.5.5，审计可复现 |
| `idf_modem` | `ModemInstance` 按卡封装、命令队列、事务代际 | 两路模组互不影响 |
| `idf_sms` | `SmsInstance` 按卡封装、换卡代际、`SPstart` 复位 | 跨卡隔离；RG-006 关联 |
| `idf_inbox` | blob v2 末尾带卡号和 ICCID，按卡过滤和删除 | 收件箱区分来源卡 |
| `idf_push` | `[SIMx]` 标记、按卡接收号码、开机续传按原卡；保留 IDF 5.x STARTTLS 随机源 | 通知区分来源卡；5.5.5 的 TLS |
| `idf_config` | `modem2` 配置区、`ConfigTransaction`、`sim2.` 导入前缀、RG-011/012 | 双卡配置与计费标记安全 |
| `idf_web`、`code/web_src` | `?sim=` 选卡、按卡接口、面向最终用户的文案 | 双卡页面 |
| `idf_esim`、`idf_lpa` | 所有 ES10/会话/重启等待都带卡号；`mbedtls_sha256` 替代 PSA | 双卡 eSIM；Mbed TLS 3.x |
| `idf_network` | TLS 会话串行化 | 双卡并发推送时控制内存峰值 |
| 测试 | `test_dual_*`、`tests/host/*` 适配层、`regression_matrix.json` | 双卡回归与 Windows 主机 |
