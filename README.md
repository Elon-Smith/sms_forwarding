![SMS Forwarding — Reliable messages. Anywhere.](assets/brand/banner.svg)

<h1>
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="assets/brand/logo_white.svg">
    <img src="assets/brand/logo_black.svg" alt="SMS Forwarding logo" width="44" align="absmiddle">
  </picture>
  双卡短信转发器
</h1>

基于 **ESP32-C3 + 两颗 ML307C 4G 模组** 的双卡短信转发器：两张 SIM 同时在线收短信，经 WiFi 转发到邮件和最多 **5 个推送通道**，并提供手机可用的网页配置与维护界面。

当前版本 **1.1.7-dual.3**，固件基于 [MineSunshineone/sms_forwarding](https://github.com/MineSunshineone/sms_forwarding) 1.1.7（MIT）扩展为双卡，原生 ESP-IDF 5.5.5。

## 主要功能

- **双卡同时收信**：两路模组各自独立收发，互不影响；任一模组重启时另一张卡照常工作。
- **短信处理**：PDU 中文解码、长短信合并、去重、收件箱、验证码一键复制、指定 SIM 发短信。
- **转发与过滤**：SMTP 邮件、Bark、Telegram、Gotify、钉钉、飞书、PushPlus、Server酱及自定义 HTTP；通知标题带 `[SIM1]` / `[SIM2]`；可按来源 SIM、发件人、关键词或正则分流，支持黑名单和失败重试。
- **保号与定时**：每张卡独立的保号（短信 / USSD / 少量流量）、每日心跳、短信体检、定时重启，以及最多 6 个可指定 SIM 的自定义任务。
- **网页维护**：WiFi 配网、两卡状态与信号、AT 终端、运行日志、配置备份恢复与固件在线升级。

## 硬件接线

ESP32-C3（4 MB Flash）与两块 ML307C-DC 模组板，串口 115200。方向以 ESP32-C3 为准：TX 接模组 RX，RX 接模组 TX。

| 对象 | ESP32-C3 串口 | TX | RX | EN（供电控制） |
| --- | --- | --- | --- | --- |
| SIM1 模组 | UART1 | GPIO3 | GPIO4 | GPIO5 |
| SIM2 模组 | UART0 | GPIO6 | GPIO7 | GPIO10 |
| 调试 / 烧录 | USB Serial/JTAG | GPIO18/19 | — | — |

- 两块模组与 ESP32-C3 必须共地；请确认模组板自带电平转换，不要把模组 1.8 V 串口直接接到 3.3 V 引脚。
- 两块模组同时注册、发送时峰值电流较大，请使用足够余量的 5 V 电源。
- GPIO9（BOOT 键）在设备正常运行时长按 5 秒，会重新开启配网热点。

## 首次安装与升级

| 文件 | 用途 |
| --- | --- |
| `first-install-4MB.bin` | 首次安装或整机重刷，从地址 **`0x0`** 写入完整 4 MB 镜像 |
| `ota.bin` | 已在运行的设备，在网页 **系统设置 → 固件升级** 上传 |

完整包与升级包不能混用。首次安装会覆盖设备上旧的配置和收件箱，但不会清空 SIM 卡里的短信。可用 [Flash Download Tool](https://docs.espressif.com/projects/esp-test-tools/en/latest/esp32c3/production_stage/tools/flash_download_tool.html) 写入，或使用本仓库的 `tools/first_install.py`（先校验芯片与 MAC、两次完整备份 Flash，再写入并校验）。

在线升级会校验项目标识与版本，拒绝上游单卡固件和损坏文件；可填写清单中的 SHA-256 做额外校验。

## 配网与登录

1. 首次启动（或 WiFi 连接失败）时，设备开启开放热点 `SMS-Forwarder-XXXX`。
2. 手机连接该热点，打开 **`http://192.168.4.1`**，选择 2.4 GHz WiFi 并输入密码。
3. 连接成功后页面会显示设备的 IP 地址和 `http://sms.local`，约 20 秒后热点自动关闭；把手机切回自己的 WiFi 后打开该地址。部分安卓手机不支持 `.local`，请使用 IP 地址。
4. 默认账号 `admin` / `admin123`，**首次登录后请在“系统设置”中修改密码**。

## 双卡使用说明

- 页面顶部的 **当前 SIM** 决定收发短信、网络设置、保号、AT 终端等操作作用于哪张卡；概览页顶部同时显示两张卡的状态，点击另一张卡即可切换。
- 推送通道、邮件、转发规则、黑名单、账号和 WiFi 为两卡共用；蜂窝数据、APN、PIN/PUK、保号、来电通知和 NET 指示灯按卡分别保存。
- 转发规则的“来源 SIM”可限定只处理某张卡的短信；不限定则两卡都适用。
- 管理员号码可向任一张卡发送 `SMS:号码:内容` 让收到指令的那张卡代发短信，或发送 `RESET` 重启设备。

## 已知限制

- **管理员短信与换卡**：管理员 `SMS:` 指令排队等待发送期间如果恰好更换了这张 SIM，可能由新卡发出并计费（问题编号 RG-005，当前版本暂不修改）。换卡前请避免向设备发送管理员指令。
- 待发送与待重试的通知保存在内存中，断电后不会补发；收件箱保留最近 50 条。
- 来电通知和 eSIM 下载 / 切换取决于 SIM 卡、模组固件和运营商支持，尚未在实机上完整验证。
- 双卡版配置格式与上游单卡版不同，刷回单卡固件需要重新配置。

## 开发与构建

固定使用 **ESP-IDF 5.5.5**（目标 ESP32-C3、4 MB Flash）。构建前会给 SDK 的 Mbed TLS 打一个仓库自带的兼容补丁（`patches/idf5.5.5/`），**建议使用一份独立的 SDK 副本**，不要修改其他工程共用的 SDK。

```powershell
# 修改网页后重新生成静态资源（可编辑源文件在 code/web_src/）
python tools\build_web_assets.py
python tools\build_web_assets.py --check

# 编译 / 烧录 / 串口日志（路径与 COM 口按实际替换）
powershell -ExecutionPolicy Bypass -File tools\idf.ps1 build -IdfPath D:\dev\sms-sdk-idf-v5.5.5 -IdfToolsPath C:\Espressif
powershell -ExecutionPolicy Bypass -File tools\idf.ps1 flash -Port COM5 -IdfPath D:\dev\sms-sdk-idf-v5.5.5 -IdfToolsPath C:\Espressif
powershell -ExecutionPolicy Bypass -File tools\idf.ps1 monitor -Port COM5 -IdfPath D:\dev\sms-sdk-idf-v5.5.5 -IdfToolsPath C:\Espressif

# 主机回归测试（Windows 可用 Zig 作为 C/C++ 编译器）
$env:CXX = '<zig.exe 路径> c++ -Dtimegm=_mkgmtime -Wno-nullability-completeness'
$env:CC  = '<zig.exe 路径> cc'
python -X utf8 tools\test_all.py
```

构建产物在 `build/idf5.5.5`；`python tools/package_candidate.py` 生成带校验清单的安装包到 `dist/`。网页预览：`python preview\build_preview.py`（控制台）与 `python preview\build_ap_preview.py`（配网页），使用模拟数据，不连接设备。

## 文档

- [双卡接线、构建与安装](dev_doc/upstream_dual_modem.md) · [回归测试与问题台账](dev_doc/regression_and_upstream_fixes.md) · [上游更新流程](dev_doc/upstream_sync.md)
- [使用与开发指南（上游）](dev_doc/usage_guide.md) · [架构与数据流](dev_doc/architecture.md) · [组件职责](dev_doc/module_details.md) · [接口参考](dev_doc/api_reference.md)
- [工程约定](AGENTS.md)

## 致谢与许可

感谢上游 [MineSunshineone/sms_forwarding](https://github.com/MineSunshineone/sms_forwarding) 与 [LINUX DO](https://linux.do) 社区。项目采用 [MIT License](LICENSE)。
