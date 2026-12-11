# 离线回归与上游修复维护台账

更新日期：2026-12-11。唯一工程：`D:\Workspace\SMS-Forwarder`（原 `SMS-Forwarder-C3-upstream-dual`）。最新一轮见文末“2026-12-11 上游 1.1.8 同步”；2026-11-30 的记录见“2026-11-30 稳定性与界面整理”。

## 当前结论

**离线总回归未通过：44 组中 43 组通过，1 组阻断失败（RG-005）。**（2026-12-11 合入上游 1.1.8 后；此前为 40 组中 39 组通过。） 用户明确选择“暂不修改，保留阻断项”，因此管理员短信生产行为未修改，测试保持真实失败，退出码为 1。不能宣称全部功能正常，也不能将本次诊断镜像作为通过回归的候选。

SDK／交付／同步专项 25 项通过、零跳过；网页生成资源一致。原生 ESP-IDF 5.5.5 构建及环境审计通过。此次未烧录、未连接设备、未发送真实短信或外部通知、未执行真实 eSIM 操作、未触发云端 CI。原工程保留。硬件验收仍为 `hardware_acceptance=false`；原有 `CANDIDATE_HARDWARE_PENDING` 状态不得提升。

“组通过”仅说明组内已实现断言通过。所有 39 条注册路由、8 个网页面板和 21 类后台工作函数/定时回调已登记；这不是 39 条接口的完整端到端通过证明。完整覆盖明细及边界是 [tests/regression_matrix.json](../tests/regression_matrix.json)。未动态执行完整处理器的条目明确标为 `component` 或 `review`，不得改称接口通过。

## 基线和环境

| 项目 | 本轮记录 |
|---|---|
| 本地源码基线 | `6439da9067dd3e0b80d958f9b4cac11d05240d14` |
| 本轮工作分支 | `codex/offline-regression-20261018`；工作区修改未提交 |
| 上游 | `MineSunshineone/sms_forwarding`，`master`，`d4271d46f40bca215d2fba966b83051a1a4460be`；以 `upstream.lock.json` 为准 |
| 独立 SDK | `D:\dev\sms-sdk-idf-v5.5.5`；提交 `b774170ff46c393eeb5e495ea37936038d3f4f4f` |
| SDK 补丁 | `patches/idf5.5.5/0001-x509-parse-all-certificate-policy-oids.patch`；Mbed TLS 3.6.6 |
| IDF Python | `C:\Espressif\python_env\idf5.5_py3.11_env\Scripts\python.exe`，3.11.9 |
| C3 编译器 | GCC 14.2.0，`esp-14.2.0_20260121`；禁用 ccache |
| 主机测试 | Windows、Python 3.11、Node 24.21.0、已有 Zig C/C++ 编译器 |
| 主机编译兼容 | `timegm=_mkgmtime`；`host_time.h` 仅给 Windows 主机夹具提供 `gmtime_r`；固件使用 SDK 实现 |
| 镜像身份 | `sms_forwarding_dual` / `1.1.7-dual.2-idf555` / `v5.5.5-dirty`（已审计的 SDK 补丁） |

未修改共享 `C:\esp\v5.5.5\esp-idf`，未安装 SDK、未使用 6.x 或 Arduino。仅调用旧工程中的既有主机编译器，不迁入其源码、配置或凭据。主机 POSIX regex 在 Windows 使用已有适配层；Linux CI 使用系统 regex，因此仍需在获准的候选流程中验证 Linux 实际运行，本轮未声称云端已通过。

## 可复现命令

在本工程运行，主机编译器可替换成支持 C++17 的 `c++`。测试所有短信/网络/存储操作都使用模拟边界。

```powershell
Set-Location D:\Workspace\SMS-Forwarder
# Zig 主机编译器保存在本工程忽略跟踪的 .host-tools/ 中
$env:CXX='D:/Workspace/SMS-Forwarder/.host-tools/ziglang/zig.exe c++ -Dtimegm=_mkgmtime -Wno-nullability-completeness'
$env:CC='D:/Workspace/SMS-Forwarder/.host-tools/ziglang/zig.exe cc'
$env:PATH='D:\Software\NodeJS\node-v24.21.0-win-x64;'+$env:PATH
$env:IDF_PATH='D:/dev/sms-sdk-idf-v5.5.5'
$env:TEST_OUTPUT='build/regression-20261018'
python -X utf8 tools/test_all.py --require-sdk
# 当前应返回 1，唯一失败为 admin_generation；不得忽略退出码。

# 单项复现；suite 名称见 test_functional.py 的 SUITES
python -X utf8 tools/test_functional.py --suite admin_generation
python -X utf8 tools/test_functional.py --suite web_contracts
python -X utf8 tools/test_functional.py --suite real_pdu
python -X utf8 tools/test_functional.py --suite scheduled_actions
python -X utf8 tools/test_regression_inventory.py
python -X utf8 tools/build_web_assets.py --check

# 无 SDK 主机阶段允许明确记录 PARTIAL，不能据此声明 SDK 通过
python -X utf8 tools/test_all.py
# 固定 SDK 阶段强制零跳过；缺少 IDF_PATH 或存在跳过均失败
python -X utf8 tools/test_sdk_suite.py --require-sdk

# 本轮只执行诊断构建，不 package_candidate、不 flash、不 monitor
powershell -ExecutionPolicy Bypass -File tools/idf.ps1 build -IdfPath D:\dev\sms-sdk-idf-v5.5.5 -IdfToolsPath C:\Espressif
```

生产算法来自整个组件、生产头文件或 `host_regression.function()` 提取的生产函数。夹具替换 UART/HTTP/SMTP/TLS/时钟/NVS/任务调度边界；PDU 输出使用独立 Python TPDU 解析器检查，JSON/URL/MIME 使用标准库解析。网络签名和部分摘要边界注入结果，不能用这些夹具声称已验证真实 TLS/服务端接受；真实 SHA 与证书回调另由 SDK 专项验证。抽取函数名/源上下文改变必须重新审查夹具，不得把旧实现拷入测试绕过变更。

## 功能矩阵

`handler`：完整生产处理函数在模拟 I/O 下执行；`component`：关联生产组件/网页逻辑通过，完整接口或后台线程未执行；`review`：源码登记及审查，没有动态功能通过结论。机器矩阵逐条记录路由方法、函数、组别和级别。

| 功能组 | 生产实现 | 自动回归及主要断言 | 结果与边界 |
|---|---|---|---|
| 双卡归属 | idf_board / idf_web::dispatch / idf_modem | dual_dispatch、dual_owner、dual_target_ui_test；默认 SIM1、SIM2、重复/编码/非法 sim、owner | 通过；实机双 UART 待验收 |
| 短信接收 | idf_sms / idf_pdu | dual_sms、sms_pipeline、real_pdu、sms_timestamp；真实 GSM7/UCS2/emoji、8/16bit UDH、分段/重复/缺段/超时/容量、黑名单、卡代际 | 通过；真实 RF/短信存储待验收 |
| 短信发送/管理员 | idf_sms | sms_pipeline；PDU、分段、UART 超时不重试、管理员身份/语法/忙/RESET；admin_generation | 普通路径通过；RG-005 **失败阻断** |
| UART/刷新 | idf_modem | modem_uart、modem_refresh；超时、迟到响应、卡身份与刷新 | 通过；真实模块固件时序待验收 |
| 收发件箱 | idf_inbox / idf_web | inbox_storage、web_contracts；50/10 容量、持久化重载、UTF8、坏 blob、跨卡删除/重发拒绝、队列满 | 通过；写失败保留 RAM，不保证断电持久性；真实 NVS 待验收 |
| 推送 | idf_push | push_protocol；10 通道 × 2 SIM × 2 通知模式，JSON/URL/HTML 转义、规则、HTTP 错误 | 通过；外部服务、真实 HMAC/TLS 会话待验收 |
| SMTP | idf_push | smtp_protocol；465/STARTTLS、分片/多行响应、协议失败阶段、长度/截止时间、MIME/头注入 | 通过；模拟 socket/TLS，真实邮箱待验收 |
| 队列/完成 | idf_push | dual_push、forward_completion；离线卡隔离、重试、队列满、每个目标完成才标已转发、失败取消 | 通过；FreeRTOS 长时并发/耗尽恢复待验收 |
| 配置与恢复 | idf_config | dual_config；完整双 bank 实现、268 个写失败点、重载只能整旧/整新、备份恢复、凭据隔离、容量不足、出厂默认 | 通过；HTTP 整体/真实掉电另验 |
| 保号/心跳/任务 | idf_config / idf_web / idf_sms_reply_check | dual_config、daily_heartbeat、scheduled_sms_health、scheduled_actions、keepalive_ui_test、test_scheduled_sms_ui；六槽四动作、跨日、回复、配置变化拒绝旧标记 | 通过；持续调度和实际计费动作未执行 |
| 网页/认证 | idf_web / code/web_src | web_contracts、dual_dispatch、web_performance、两项遗漏 JS 测试 × 两 SIM；认证/AP 白名单/CSRF、参数、错误反馈、导航/刷新竞争、模板缓存 | 通过；完整真浏览器/设备 HTTP 集成待验收 |
| 资源 | build_web_assets / code/web_assets | web_resources、javascript_syntax | 通过，未修改网页生产资源 |
| 配网/重连 | idf_wifi / idf_web | ap_provisioning、ap_provisioning_ui_test、wifi_reconnect；保存、连接前提、断线退避、IP、AP 保留/关闭、多网络选网触发 | 通过；DNS/mDNS/SNTP/扫描/BOOT 实际运行待验收 |
| 蜂窝请求 | idf_modem / idf_web | cellular_http、scheduled_actions | 通过；运营商 PDP/TLS/流量待验收 |
| AT/USSD/飞行 | idf_web | web_controls；双 SIM、POST、命令长度/换行拒绝、忙、错误、查询失败不盲切模式 | 通过；SIM PUK、重置、NET 灯完整流程仅源码审查 |
| 被动来电 | idf_sms | incoming_calls；RING/CLIP、延迟 CLCC、未知号码、去重、黑名单、关闭、队列满、双卡状态 | 通过；真实来电仍待验收 |
| eSIM | idf_esim_codec / idf_lpa / idf_web | esim_codec、sdk_and_delivery；TLV 长度/嵌套/截断、CSIM、SHA/HTTP callback/证书 | 组件通过；HTTP capability 门控源码审查，Profile 列表/切换/安装等完整流程未动态验收 |
| 日志/维护 | idf_logbuf / idf_web | web_performance、web_contracts、dual_config；日志环回/空轮询、认证、配置出厂 | 组件通过；日志下载、prevlog、coredump 读/清理、真实重启未动态验收 |
| OTA | idf_web / idf_firmware_identity | ota_rejection、sdk_and_delivery；完整上传处理器，1/13/1024 字节分片、边界、大小、SHA、超时、身份、擦写/结束/启动 API 错误 | 通过；Flash API 和摘要注入，实际 OTA/回滚待验收 |
| 交付/更新 | tools/tests / verify_build | 25 项 SDK/镜像/补丁/上游同步专项；候选身份和 checksum、授权基线、冲突/重复处理 | 通过；GitHub API 使用模拟，不代表云端运行 |

8 个面板：atterm、inbox、keepalive、log、overview、push、settings、sim；另有 AP 配网页 `ap.html`。21 类任务/回调包括双卡 modem/sms worker（每类各两实例）、管理员短信/重启、通知 worker、prevlog 保存、网页配置应用/重启/eSIM/保号/调度/蜂窝请求、Wi-Fi 记忆/DNS/mDNS/选网/按键/连接观察、AP 关闭和重连定时器。详见机器矩阵，后台长时循环不因其子函数通过而记作整线程通过。

## 问题台账（稳定编号）

### RG-001：两个网页测试未接入、模拟环境缺 URL/location — 已修复

- 复现：单跑 `ui_notifications_test.js` / `web_loading_test.js` 缺 `location`/`URL`；总入口未运行它们，因此原 21 组通过不能发现遗漏。
- 原因：网页引入按 URL 选卡后，测试环境未同步，总入口人工枚举漏项。
- 位置：上述两个测试、`tools/test_all.py`、`test_regression_inventory.py`。
- 修复：补浏览器 URL/location 边界；分别运行 SIM1/SIM2 并断言请求归属；登记检查防止再次遗漏独立测试。仅测试改动，无生产接口影响。
- 回归：`ui_notifications_test_sim1/2`、`web_loading_test_sim1/2` 和 `regression_inventory` 通过。

### RG-002：SDK 跳过可能被误报通过 — 已修复

- 复现条件：没有 `IDF_PATH` 时 unittest 原生 SDK 用例 skip，但进程通常返回 0。
- 位置：`tools/test_sdk_suite.py`、`tools/test_all.py`、`.github/workflows/build.yml`。
- 修复：输出 `tests_run/failures/errors/skipped` 明细；无 SDK 阶段显式 PARTIAL；固定 SDK 阶段 `--require-sdk`，缺路径或任何跳过返回非零。主机 job 失败时 build 不启动；SDK 失败时 shell `set -e` 停止打包。
- 证据：`sdk-results.json` 25 项、零跳过；`gates/` 保存缺 SDK 的失败及部分覆盖验证。无固件行为变化。

### RG-003：Bark 数字参数生成无效 JSON — 已修复

- 复现输入：自定义 `badge=+1`、`01`、`-01`、`00`。Python JSON 解析器拒绝生产请求体。
- 根因：`is_integer_literal()` 将不符合 JSON 整数字面量的字符串作为裸数字拼接。
- 位置：`components/idf_push/idf_push.cpp::is_integer_literal`。
- 修复：禁止前导 `+` 和多位前导 `0`，这些值沿用字符串输出；标准整数行为不变，不改通道接口。
- 证据：`regression-plan-20261018/push-protocol-before.log`；修复后 `push_protocol.log`，含 40 个组合和 4 个数字边界。

### RG-004：CSRF 头读取异常被当作缺失 — 已按用户批准修复

- 复现：POST 带超过 159 字节的 Origin，不带另外两个头，读头返回截断，旧代码按“无 Origin 脚本”放行。不会自行绕过账号认证，但削弱已认证浏览器请求的来源限制。
- 根因：未区分 `ESP_ERR_NOT_FOUND` 与截断/其他读取错误。
- 位置：`components/idf_web/idf_web.cpp::origin_allowed`。
- 最小修复：Origin / Sec-Fetch-Site / X-SMS-CSRF 读取异常 fail closed；只有 NOT_FOUND 才走原缺失兼容路径。保留正常同源、自定义 CSRF 头、无这些头脚本的既有行为。
- 用户决定：2026-10-18 “批准上述最小修复”。
- 证据：`regression-plan-20261018/web-contracts-before.log`；修复后 `web_contracts.log`，含各头超长及任意读取错误。

### RG-005：管理员短信排队后换卡可能使用新卡计费 — 未修复，阻断

- 复现：SIM2 收到合法管理员 `SMS:12345:queued-before-swap`；任务创建后、执行前将身份 generation 从 1 改为 2；实际生产任务仍调用 PDU 发送。夹具捕获了新卡发送调用，无真实费用。
- 根因：`AdminSmsTaskArg` 仅保存 owner/号码/正文，未固定收短信时卡身份；任务延迟后从当前模组读取 generation，旧命令与新卡身份混用。普通短信的旧卡拒绝发生在管理员命令处理之后。
- 涉及位置：`components/idf_sms/idf_sms.cpp` 的 `AdminSmsTaskArg`、`process_sms_content`、`process_admin_command`、`admin_sms_task`、内部发送前校验。
- 最佳后续方案：任务携带接收时 generation；处理管理员命令之前拒绝过期接收事件；内部发送接口在发出 AT 前比较期望代际，并让现有 UART/PDU generation 检查贯穿发送。身份变化取消旧任务，正常语法和公开 API 保持不变。
- 用户决定：2026-10-18 “暂不修改，保留阻断项”。本轮未修改上述生产代码，不可视作已授权实施建议方案。
- 回归：`admin_generation` 使用真实管理员处理及发送函数、真实 PDU 编码、模拟任务/UART。断言“换卡后不得提交 PDU”真实失败；不 xfail、不 skip、不反向断言危险行为为通过。
- 证据：`regression-plan-20261018/admin-generation-before.log`、`regression-20261018/admin_generation.log`。总回归返回 1，候选构建流程被阻断。后续只有用户授权并完成修复/复测，才能解除。

### RG-006：GSM7 打包读取未初始化尾字节 — 已修复

- 复现：真实 PDU 编码主机测试发生负值左移的未定义行为检查失败。
- 根因：`utf8_to_packed7bit` 每轮读 `gsm7bit[r+1]`，最后尾字节未初始化；有符号 char 参与移位。
- 位置：`components/idf_pdu/pdulib.cpp::PDU::utf8_to_packed7bit`。
- 修复：局部数组零初始化，移位前转 unsigned char。保持分段策略、UDH、外部 API 不变。
- 证据：`regression-plan-20261018/pdu-before.log`；修复后 `real_pdu.log` / `sms_pipeline.log`。独立解码验证 ASCII、中文、emoji、GSM7 扩展字符及多段输出。

### RG-007：定时提醒邮件队列满仍报告成功 — 已修复

- 复现：提醒动作、邮件已配置、推送入队数 0、邮件入队返回 false；旧生产函数仍返回成功并显示“邮件已入队”。
- 根因：`sched_run_action` 将“邮件配置有效”当作“邮件已入队”，忽略返回值。
- 位置：`components/idf_web/idf_web.cpp::sched_run_action` 的 action 0 分支。
- 修复：将邮件入队返回值纳入成功判断；推送或邮件至少一个成功入队才成功。无配置/接口格式变化；所有通道失败时恢复已有失败反馈和重试分支，不新增计费动作。
- 证据：`regression-plan-20261018/scheduled-actions-before.log`；修复后 `scheduled_actions.log`，含六槽四动作双 SIM、失败/回复超时/队列满断言。

## 构建与证据目录

本机原始证据在忽略跟踪的 `build/`，不包含真实号码、短信或凭据；日志内 `.invalid`、`example.test` 和电话号码均为夹具数据。需要跨机器保留时归档整个证据目录并记录 SHA-256，不能只保存聊天摘要。

| 证据 | 路径 |
|---|---|
| 本次逐组结果/原始日志 | `build/regression-20261018/results.json`、同目录 `<组名>.log` |
| 源码与结果身份 | `summary.json`、`source-manifest.json`；总入口在测试开始/结束比较源码哈希，变化则失败 |
| 修复前证据 | `build/regression-plan-20261018/*-before.log` |
| SDK 明细 | `build/regression-20261018/sdk-results.json`、`sdk_and_delivery.log` |
| 原生构建日志 | `build/regression-20261018/native-build.log` |
| 构建审计 | `build/idf5.5.5/environment-audit.json`；记录工具链、补丁、源根、1007 编译单元、2527 头依赖、分区和镜像 hash |
| 诊断镜像 | `build/idf5.5.5/sms_forwarding_dual.bin`；大小 `0x151390`，OTA 槽 `0x1a0000`，剩余 `0x4ec70`（约 19%） |
| 诊断 ELF | `build/idf5.5.5/sms_forwarding_dual.elf`；本轮 SHA-256 `8a8985450359ddbe4eee6ccf15e3260fb2e8c8b51c0eddceb0d80f4aa36209c7` |
| 分问题修改及最终交付清单 | `build/regression-20261018/change-groups/`、`delivery.json` |

镜像版本字符串沿用原值，不能单凭版本判断源码；应结合本轮未提交工作区的 `source-manifest.json`、补丁文件、ELF/应用 SHA 和构建审计。审计通过不覆盖 RG-005，也不证明设备启动和运行通过。

## 上游更新时必须执行的修复流程

1. 按 [upstream_sync.md](upstream_sync.md) 保留当前 HEAD、dirty diff、源码 hash、SDK/固件审计；确认用户批准的精确上游 SHA。只在独立分支适配，原工程和已有候选保留。自动提醒不授权合并、升级 SDK 或设备操作。
2. 对比 `upstream.lock.json` 到获准 SHA 的改动，核查生产模块、注册路由、面板、任务、配置格式、分区、工具链、CI、SDK patch。运行 inventory；任何新增入口必须登记实现、测试及边界，不得只改计数消除失败。
3. **逐项处理 RG-001 至 RG-007**，记录“仍需保留 / 上游已修复 / 需要重新适配 / 用户暂缓”。按输入和行为判断，不按文件是否能自动 merge 判断。RG-005 仍需后续授权，不能随同步悄悄修复或删除阻断用例。
4. 上游已修复：在不叠加本地补丁的候选上运行原回归，确认相同缺陷被覆盖，再移除重复补丁；**保留回归用例和稳定编号**，记录上游提交与新证据。移除补丁不能改成删除测试。
5. 重新适配：先保留可复现失败日志，再做最小生产变更；不更改公开路由、sim 语义、配置格式/分区。对配置损坏、跨卡计费、认证绕过、启动失败先报告具体方案并等待批准；其余独立检查继续。
6. 运行问题专项、所有既有和新增测试、资源一致性；固定 SDK 阶段强制零跳过。`results/summary/sdk-results` 不能有失败或未说明的 partial；源码在测试期间变化必须重新执行。保留正常、失败、边界输入与预期值。
7. 使用独立 5.5.5 SDK 原生构建并审计工具链、补丁、镜像身份、分区容量和源码路径；新增编译单元/外部依赖需审查。只有回归和审计均通过，才进入现有候选打包流程。当前 RG-005 未解除时仅允许诊断构建。
8. 更新本文件的基线、逐项判定、功能矩阵、命令、结果和证据 hash。提交按问题分组，便于审核/回退；不能把原始私有数据或忽略目录日志上传为源码。上游合并、云端发布和实机操作沿用各自授权流程。

更新记录模板：

| 日期/源码/上游 SHA | 问题编号 | 判定 | 保留/删除/适配位置 | 专项+全量结果与证据 | 审核/剩余边界 |
|---|---|---|---|---|---|
| 2026-10-18 / 6439da9 + 本轮工作区 / d4271d46 | RG-001/002/003/004/006/007 | 本地已修复 | 见各节 | 39 通过、RG-005 失败；SDK 25/25；构建审计通过 | 全量未通过，实机待验收 |
| 2026-10-18 / 同上 | RG-005 | 用户暂缓 | 仅加入失败用例，生产逻辑未改 | admin_generation FAIL | 候选阻断 |

## 待验收清单

- 解除 RG-005（需后续明确授权），在双卡代际变化前后、接收事件延迟及任务已排队场景验证无跨卡计费。
- 对机器矩阵 `component/review` 条目补完整 HTTP/后台集成验证；尤其 eSIM capability 拒绝/缓存失效、配置 HTTP 流程、日志下载/转储、持续调度和设备启动失败清理。这些不能以源码审查或编译成功代替。
- 真实双 UART/模块身份/电源、收发中英文分段短信、被动来电、换卡、忙和超时恢复；任何计费操作先确认授权及预算。
- 外部推送十种服务、SMTP/TLS、Wi-Fi 扫描/DNS/mDNS/SNTP、多网络恢复、蜂窝 PDP/TLS；不以请求体正确推断服务端接受。
- NVS 真实掉电/容量边界、恢复备份、日志及收发件箱重启；OTA 中断/错误镜像/启动/回滚。
- 获准后执行保号、跨日、配置变化取消、eSIM 操作；长时间双卡并发、内存/任务栈及连续稳定性。（旧工程已于 2026-11-30 按用户决定清理。）

## 2026-11-30 稳定性与界面整理

按用户要求：保留本工程并改名为 `D:\Workspace\SMS-Forwarder`，删除 `SMS-Forwarder-C3`（含其 hardware-tests）与 SIMGuard 工程；版本 `1.1.7-dual.3`。RG-005 用户再次决定暂缓，`admin_generation` 保持真实失败。未烧录、未连接设备。

| 编号 | 问题 | 处理 |
|---|---|---|
| RG-008 | 网页后台任务（保号、定时任务、ping、eSIM、SIM 设置下发）与管理员短信任务在 `std::string` 等局部对象存活时调用 `vTaskDelete`，每次运行泄漏堆 | 工作函数改为正常 return，由 `create_task` 包装统一删除任务；管理员任务局部对象放入内层作用域 |
| RG-009 | `/status` 的 `smsTotal` 在 SIM2 页把 SIM2 计数加两次、漏掉 SIM1 | 改为显式两卡合计 |
| RG-010 | 保号失败只写 RAM 日志，不通知 | 失败时推送/邮件一次维护通知 |
| RG-011 | 导入旧备份会回退保号/定时任务执行标记；保存定时任务在持久化锁外读取 `lastRun`，可能覆盖执行线程刚写入的标记 → 计费动作重复 | 导入时标记不得回退；保存时在事务内读取 |
| RG-012 | 32 字节 SSID、64 位十六进制 PSK 被 `strlcpy` 截掉最后一位 | 按长度复制定长字段 |
| RG-013 | 心跳无可用通道时每分钟两行日志，挤掉 120 行日志环 | 无通道时每天只记一次，仍每分钟检查 |
| RG-014 | 配网热点 192.168.1.1/24 与常见家用路由同网段，热点与 STA 同时在线时可能劫持本机 DNS/路由 | 热点改为 192.168.4.1/24 |
| UI | 复制按钮在 http 页面不可用、恢复出厂提示错误（WiFi 也会清空）、iOS 输入框缩放、双卡状态显示英文内部状态等 | 见提交 “Polish phone console and provisioning page for release” |

已核实但本轮按用户决定未修改（模组核心逻辑，需实机验证后再处理）：任意 AT 命令超时都会硬重启对应模组（如 SIM 存储短信很多时 `CMGL` 轮询超时可能反复重启）；跨任务命令最长约 5 秒才被模组任务处理；命令未真正执行（队列满/eSIM 会话占用）也会触发发短信前的硬重启；长短信分段过期时残段被静默丢弃；BOOT 长按开启的热点在未提交时不会自动关闭。另：2026-10-15 的 12 小时采样在开始约 3 分钟后全部请求失败（先 URLError、后 RemoteDisconnected），现有记录不足以判定是设备 HTTP 服务还是电脑网络所致，需在实机重新采样。

验证（2026-11-30，未连接设备）：`tools/test_all.py` 40 组中 38 组通过，`admin_generation`（RG-005，暂缓）按预期失败，`sdk_and_delivery` 在无 SDK 阶段为 PARTIAL；随后以独立 SDK 副本运行 `tools/test_sdk_suite.py --require-sdk` 25 项全部通过、零跳过。`tools/idf.ps1 build`（SDK 副本 `D:\dev\sms-sdk-idf-v5.5.5`，已打仓库补丁）编译通过，`verify_build` PASS（1007 编译单元），应用镜像 `0x1522e0`，OTA 槽剩余 `0x4dd20`（约 19%），本工程源码无新增编译警告。网页在 375×812 预览下检查了配网页、概览、收发短信和系统设置。未烧录、未实测。

## 2026-12-11 上游 1.1.8 同步（手动路径）

上游 `MineSunshineone/sms_forwarding` 从 `d4271d46` 前进到 `b7e7ebb7`（1.1.8，2 个提交）。改动涉及 `CMakeLists.txt`、`sdkconfig.defaults`、`tools/idf.ps1` 和 `.github/workflows/`，这些都是同步脚本的保护文件；另有 38 个文件双方都改过。因此本轮不走 Actions 批准流程，按[手动路径](upstream_sync.md#手动同步路径)在本地分支 `codex/sync-upstream-1.1.8` 合并（基点 `3b25913`，回退标签 `codex/dual-before-sync-1.1.8-20261211`）。版本号改为 `1.1.8-dual.1`。没有推送，没有创建 PR，没有烧录，也没有接触设备。

### 采纳的上游改动

| 上游内容 | 双卡适配 |
| --- | --- |
| PDU 解码（#42）：非文本/控制短信返回 `NonText`，照常确认、删除；截断或解码忙时走存储补收 | 并入按卡的 `SmsInstance`，在每个失败分支复位 `SPstart` |
| 收件箱四种状态（待处理 / 已转发 / 已丢弃 / 失败）、正文上限 512B、开机续传（#41） | 存储布局沿用本地 v2（末尾带卡号和 ICCID），第 2 字节改存状态，不升版本号。旧 v1/v2 数据里 0 读作待处理、1 读作已转发。开机续传**按条目自带的卡号**入队；没有卡号的旧条目标记为失败，不再续传 |
| 已发信记录可删除（#44） | 新增 `idf_sent_delete(id, sim)`。按卡页面只能删除本卡发出的记录；网页请求带 `sim` 参数 |
| `/status.wifiConnected`、Wi-Fi 丢失 IP 后恢复、连接卡住时主动重置（#45） | 直接采用 |
| 引脚改用 Kconfig（#43） | `main/Kconfig.projbuild` 新增 SIM2 三个引脚，C3 默认 6/7/10；`idf_board.h` 读取 Kconfig，继续做编译期校验；仍只支持 C3 |
| 配置并发竞态 | 本地保存全部走 `ConfigTransaction`。账号、邮件的空白回填改为在事务内读取 |
| 保号 / 定时任务执行标记：写 NVS 失败也保留在内存 | 移植到事务版本的 `idf_config_set_keepalive_last` 和 `idf_config_set_sched_last(_if)` |
| PIN/PUK 严格读取（不截断） | SIM2 的配置区同样使用 `read_sim_secret` |
| 导入配置：只统计真正生效的键，并校验转发规则 | `apply_import_key` 改为返回 bool，保留 `sim2.` 前缀和本地 RG-011 的防回退 |
| eSIM/LPA：会话改为值成员、tag 零拷贝校验、ICCID 支持十六进制、多匹配拒绝、按 `resetSeq` 等待重启完成 | 会话对象的构造函数带卡号；`resetSeq` 每个模组实例各自计数 |
| 模组 PDU 行判定、SIM 就绪后只在需要时重新注册 | 并入每个模组实例 |

### 拒绝或修正的上游改动

- **SMTP STARTTLS 随机源**：上游按 IDF 6.x 删除了 `ctr_drbg` 代码，自动合并会让 5.5.5（Mbed TLS 3.6.6）上的邮件握手失败。已恢复本地 `ESP_IDF_VERSION < 6` 分支。
- **S3 构建矩阵和 6.x 构建目录**：`build.yml` 和 `tools/idf.ps1` 保持本地 5.5.5 流程，只吸收 `menuconfig` 动作，并显式传入 `IDF_TARGET=esp32c3`。`sdkconfig.defaults.esp32s3` 保留但不使用；双卡对 S3 编译会被 `idf_board.h` 的 `#error` 拦下。
- **单卡收件箱续传**：上游 4 参数版本固定入队到 SIM1，已改为按原卡续传。
- **`run_authentication` 公共接口**：上游已改为内部接口，双卡重载一并删除，没有其他调用方。

### RG 逐项判定

| 编号 | 判定 | 说明 |
| --- | --- | --- |
| RG-001 | 仍需保留 | 上游新增的 `inbox_and_status_ui_test.js` 也补了 `URL` / `location`，已接入 `test_all.py` |
| RG-002 | 仍需保留 | SDK 阶段仍要求零跳过 |
| RG-003 | 仍需保留 | 上游没有改 Bark 参数生成 |
| RG-004 | 仍需保留 | 上游没有改 CSRF 读取 |
| RG-005 | 用户暂缓 | 生产逻辑未改，`admin_generation` 仍然失败、阻断候选 |
| RG-006 | 仍需保留 | 上游重写了 PDU 解码，但没有动 GSM7 打包；本地补丁原样保留 |
| RG-007 ～ RG-014 | 仍需保留 | 上游没有涉及；RG-011 与上游的“执行标记保留在内存”同时生效 |

### 本轮环境变化

- `.host-tools/ziglang` 在 2026-12-07 被改动过，缺少 `lib/std/Build/`，Zig 无法编译主机运行库，原有的本地测试也会失败。本轮没有修复它，改用机器上已有的 MSYS2 `g++` 16.2.0（`C:\msys64\ucrt64\bin`，`CXX='C:/msys64/ucrt64/bin/g++.exe -Dtimegm=_mkgmtime'`）。
- 上游的 3 个 C++ 测试改为用 `shlex` 拆分 `CXX`，并补上 `idf_board` / `idf_network` 头文件路径、`tests/host/host_time.h`、`tests/host/stubs`（POSIX regex），以及 Mbed TLS 3.x 的 `mbedtls_sha256` 桩；同时改成调用按卡的接口签名。断言本身没有放宽。

### 结果

| 检查 | 结果 |
| --- | --- |
| 全量回归 `python -X utf8 tools/test_all.py --require-sdk` | 44 组中 43 组通过；唯一失败为 `admin_generation`（RG-005，用户暂缓），退出码 1；运行期间源码未变化 |
| SDK / 交付 / 同步专项 | 25 项通过，0 跳过 |
| 上游新增回归 | `pdu_decode`、`inbox_and_config_fixes`、`esim_lpa_fixes`、`inbox_and_status_ui_test` 全部通过，已接入 `test_all.py` |
| 本地夹具适配 | `web_contracts` 增加已发信按卡删除、重发状态回滚的断言；`wifi_reconnect` 增加丢失 IP、连接卡滞重置的断言；`inbox_storage` 改为 512B 边界；`dual_push`、`dual_config`、`esim_codec`、`ota_rejection` 补齐 g++ 和新依赖 |
| 网页资源 | 一致（`build_web_assets.py --check`） |
| 5.5.5 原生诊断构建与审计 | 通过：1007 个编译单元，镜像身份 `sms_forwarding_dual` / `1.1.8-dual.1` / `v5.5.5-dirty`；镜像 1,390,880 字节，OTA 槽剩余 313,056 字节（18%，上次为 322,768 字节）；镜像 SHA-256 `7700a424a1e96e531c83306cea23648b11a0526decb2c1b62486be1306fdc3db` |
| Kconfig 引脚 | 生成的配置为 SIM1 3/4/5、SIM2 6/7/10、BOOT 9，与原接线一致 |

证据目录 `build/regression-20261211/`（不跟踪）：`summary.json` SHA-256 `532e29e2e89c55e1e2893e770f9658b2a323cbfa48fea9890ec78f4af3895e4c`，`results.json` SHA-256 `c2e4145cbafa5573f88a6c5e7bb1f60922990e9a27fd0e12f1dac7ef38061dc0`。RG-005 未解除，因此只做诊断构建：没有运行 `package_candidate`，没有烧录。

### 兼容性与剩余边界

- **首次从 1.1.7-dual.x 升级**：旧固件投递失败的条目存的也是“未转发”（0），新固件会把它们当作“待处理”，开机时按原卡重新转发一次，之后会标记为已转发或失败，不会循环。转发只走推送和邮件，不发计费短信。
- **降级**：回到 1.1.7-dual.3 时，状态 2/3 会被读成“已转发”，不会丢数据。
- 双卡开机续传、已发信按卡删除、Kconfig 引脚都还没有实机验证；`hardware_acceptance` 保持 false。
