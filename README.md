# ESP32 4-Mic Array Collector

XIAO ESP32-S3 / ESP32-C5 + reSpeaker XVF3800 录音终端。工程基于 ESP-IDF 6（已在 6.0.2 构建验证），包含：

- 始终启用的 `Bestlink-xxxxxx` SoftAP（`192.168.100.1`）和分页配置页面；
- NVS 持久化、Wi-Fi 扫描及手动输入、后台连接验证及失败原因记录；
- MQTT `start` / `stop` / `status` / `set` 控制面；
- XVF3800 I2C 版本、LED 参数读取和设置；
- I2S 采集任务、Audio Ring Buffer、WebSocket 发送任务及自动重连。

## 硬件和音频格式

`main/board_pins.h` 根据 ESP-IDF 目标芯片（`CONFIG_IDF_TARGET_ESP32S3` / `CONFIG_IDF_TARGET_ESP32C5`）自动选择 GPIO，I2C 控制与 I2S 音频驱动共用此映射。两块 XIAO 使用相同的板上 D 引脚位置连接 XVF3800，无需手动修改驱动中的 GPIO；其他目标芯片会在编译时报错。

| XIAO 引脚 | ESP32-S3 GPIO | ESP32-C5 GPIO | 本项目用途（ESP32 视角） |
|---|---:|---:|---|
| D4 | 5 | 23 | I2C SDA |
| D5 | 6 | 24 | I2C SCL |
| D6 | 43 | 11 | I2S DIN（接收 XVF3800 音频） |
| D7 | 44 | 12 | I2S DOUT |
| D8 | 7 | 8 | I2S WS |
| D9 | 8 | 9 | I2S BCLK |
| D10 | 9 | 10 | 预留，当前未使用 |

表中的数字为芯片 GPIO 编号；板上 UART/SPI 标注是复用功能，本项目将 D6–D9 配置为 I2S。该适配以所列 XIAO 引脚连接为前提，C5 的实际录音及 XVF3800 通信仍需实机验证。

工程默认匹配 Seeed 的录音/回放例程：ESP32 作为 I2S master 输出 BCLK/WS，采样格式为 16 kHz、stereo、32-bit、Philips I2S。采集时取左声道高 16 bit，向 WebSocket 发送裸 PCM：16 kHz、signed 16-bit little-endian、mono。WebSocket 每个 binary message 对应一个音频分段。如需以 48 kHz 采集，可在 `idf.py menuconfig` 的 `Bestlink recorder` 中修改输入采样率，工程会降采样到 16 kHz。

## 编译

```powershell
# 先进入 ESP-IDF 6.0.2 环境
# XIAO ESP32-C5
idf.py set-target esp32c5
# XIAO ESP32-S3 则使用：idf.py set-target esp32s3
idf.py build
idf.py -p COMx flash monitor
```

`sdkconfig.defaults` 当前默认目标为 ESP32-C5；切换开发板时执行对应的 `set-target`，引脚映射随目标自动切换。S3 仅支持 2.4 GHz Wi-Fi，双频功能仅适用于 C5。

工程固定引用官方 `esp-mqtt` 与 `esp_websocket_client` 源码，避免构建机依赖在线组件仓库。默认分区按 8 MB Flash 设置，如设备容量不同请修改 `sdkconfig.defaults` 和 `partitions.csv`。

## 首次配置

### PSRAM 容量检查

工程按 ESP32-C5 配置 Quad PSRAM（80 MHz）、启动初始化及 ESP-IDF 内存测试。PSRAM 加入 `heap_caps` 分配器，普通 `malloc()` 仍默认使用内部 RAM。初始化失败时继续使用内部 RAM，管理页面会报告不可用；不能把初始化失败解释为硬件容量为零。

烧录并重启后，在串口日志中查看 `PSRAM detected: ... bytes (... KiB)`。8 MiB 对应 `8388608 bytes (8192 KiB)`，这只是预期示例，实际容量以设备检测结果为准。也可登录“设备概览”，查看“PSRAM 状态”“PSRAM 检测容量”和 PSRAM 堆统计；可用堆空间不等于物理容量。

已有 `sdkconfig` 不会被 `sdkconfig.defaults` 覆盖。使用已有配置时，请在 `idf.py menuconfig` 的 `Component config → ESP PSRAM` 中同步以上设置，再编译烧录。

### 网络配置

1. 连接设备 AP `Bestlink-xxxxxx`（开放网络）。
2. 浏览器访问 `http://192.168.100.1`。
3. 使用 `admin` / `bestlink` 登录，默认进入“设备概览”，其余分页用于配置 Wi-Fi、MQTT、登录密码和固件升级。

设备启动时开启配置热点。MQTT 连接成功后自动关闭热点，检测到 MQTT 断开（包括上行 Wi-Fi 掉线）后重新开启，仍可通过 `http://192.168.100.1` 配置。热点关闭后，可从同一局域网通过设备的 STA IP 访问管理页面。

C5 初始化时配置热点切到 5 GHz 信道 36（5180 MHz）；S3 保持 2.4 GHz 信道 1。C5 保留双频扫描和连接能力，上行连接后热点随 STA 信道迁移，不能固定与 STA 使用不同频段。

在“Wi-Fi”页点击“扫描附近网络”，从列表选择 SSID，或直接手动填写 SSID 和密码（开放网络密码留空），然后点击“验证并保存”。进入页面只读取上次配置与扫描结果，不自动发起新扫描。扫描在后台执行，列表显示频段、信道、中心频率和 RSSI，优先列出 5 GHz，同频段按信号排序，同名同信道保留最强结果。选择列表只填入 SSID，不锁定频段或信道，不覆盖已输入密码；仍可手动修改 SSID。SSID 按原样提交、不去除首尾空格，长度为 1–32 字节，密码最多 64 字节。

`POST /api/wifi` 返回 HTTP 202（`accepted: true`）仅表示任务已受理；设备随后独立执行最多约 20 秒的连接验证，获取 IP 后才保存正式配置，失败则恢复原配置。热点换信道、换频段或随 MQTT 上线关闭时，电脑可能断线。请等待后通过热点或设备的 STA IP 重新访问“Wi-Fi”页查看结果。HTTP 响应丢失时已受理任务仍继续，先查看结果再决定是否重试。

最新一次网页配网的 SSID、结果和失败原因保存在 NVS，重启后仍可查看，不记录密码。认证/握手失败、未找到网络、关联失败、连接或 DHCP 超时会显示说明和驱动原因码；驱动原因不能总是精确区分密码错误与网络干扰。验证期间重启会显示“验证被设备重启中断”。新提交替换上次记录，成功清除上次失败提示。`GET /api/wifi` 使用页面登录认证，返回 `state`（空、`pending`、`success`、`fail`）、`ssid`、`message`、`current`，不返回密码；验证期间重复提交返回 HTTP 409。

首次连接及断线重连仍由驱动扫描网络，同名双频网络优先尝试 5 GHz，保留 2.4 GHz 回退。C5 的 `WIFI_BAND_MODE_AUTO` 在 2.4/5 GHz 间选择，APSTA 共用射频，配置热点跟随上行信道；扫描和连接验证均可能造成热点短暂中断；后台扫描结果在重连后仍可读取（重启后需重新扫描）。扫描失败时仍可手动输入 SSID。`POST /api/scan` 受理后台扫描并返回 HTTP 202；`GET /api/scan` 只读缓存，返回 `state`（`idle`、`pending`、`success`、`fail`）及 `networks`。扫描与网页连接验证互斥，忙时返回 HTTP 409；驱动正在连接时扫描会提示失败，稍后可重试。

“设备概览”按以下类别显示实时信息，进入分页或点击“刷新概览”重新读取：

- 设备与固件：设备 ID、ESP-IDF 版本、固件版本、芯片型号与修订、CPU 核心数、运行时间。
- 存储与内存：Flash 实测容量和构建配置；PSRAM 初始化状态与检测容量；内部 RAM、PSRAM 的总堆内存、当前可用量、启动以来最低可用量、最大连续可分配块（同时显示 KiB/MiB 和字节）。内部 RAM 统计限定为支持字节访问的内部堆，不代表芯片全部物理 SRAM；未启用 PSRAM 时不能据此判断硬件是否存在。
- STA 上行连接：连接/IP 获取状态、SSID、MAC、接入点 BSSID、RSSI、信道、频率（主信道中心频率，MHz）、IPv4、子网掩码和网关。断开时不展示旧 IP、信道或频率。
- Soft AP 配置热点：启用状态、SSID、MAC、IPv4、子网掩码、当前实际信道和频率（MHz）、安全模式、连接客户端数量及上限。热点关闭或频率读取失败时显示“不可用”。

概览接口 `/api/overview` 使用与管理页面相同的登录认证，不返回网络密码。打开概览不会自动触发 Wi-Fi 扫描。

“MQTT 通信参数”分页可修改服务器地址、端口、用户名和密码。未保存过配置时使用以下默认值：

| 参数 | 默认值 |
|---|---|
| 服务器地址 | `192.168.4.244` |
| 端口 | `11883` |
| 用户名 | `Recorders` |
| 密码 | `bestlink` |

保存后写入 NVS，重启后保留，并自动应用到 MQTT 客户端。密码不回显，输入框留空表示保留当前密码；首次配置留空则继续使用默认密码。保存成功表示参数已保存并应用，实际连接还取决于 Wi-Fi 和 MQTT 服务器是否可用。

设备 ID 是 Wi-Fi STA MAC 的 12 位小写十六进制字符串。MQTT Client ID 与设备 ID 相同；订阅 `to/recorder/<设备ID>`，响应到 `from/recorder/<设备ID>`。

ESP32-C5 的 STA 在 2.4 GHz 和 5 GHz 均使用 20 MHz 信道带宽，支持最高 802.11ax（Wi-Fi 6），可与旧协议接入点协商连接。ESP32-S3 沿用原有单频配置。

所有 MQTT 控制响应（包括 `status`）都携带当前 STA 连接信息。协议和带宽取自驱动实际协商的 PHY 模式，信道取自已关联的接入点。离线排队不会改变已生成的消息。未关联时无线参数为 `null`，无法读取 PHY 模式时仍保留有效的信道信息。

| 控制响应 | 诊断 metrics | 含义 | 示例 |
| --- | --- | --- | --- |
| `wifi-protocol` | `wifi_protocol` | 协商协议 | `"802.11ax"` |
| `wifi-bandwidth-mhz` | `wifi_bandwidth_mhz` | 信道带宽（MHz） | `20` |
| `wifi-channel` | `wifi_channel` | 主信道号 | `36` |
| `wifi-band` | — | 频段 | `"5 GHz"` |
| `wifi-frequency-mhz` | — | 主信道中心频率（MHz） | `5180` |

## 无人值守断线恢复

- 已配置的 Wi-Fi 会持续重连，没有次数上限。失败后的退避上限依次为 1、2、4、8、16、32、60 秒，每次在上限的 80%～100% 内随机等待；达到上限后继续以 48～60 秒间隔尝试。实际周期还包括连接耗时及任务调度时间。
- 单次连接 30 秒仍未获取 IP，会断开该次连接并安排下一次重试；获取 IP 后重置退避。不会因网络长期不可用而主动重启设备。
- SoftAP 和配置 HTTP 服务保持启用。配网验证仍有 20 秒等待超时；失败时恢复原配置并继续后台重连。没有原配置时停止尝试无效的新配置，等待再次配网。并发配网请求会被拒绝，避免互相覆盖。
- MQTT 仅在 Wi-Fi 获取 IP 后启动；Wi-Fi 离线时暂停重连，恢复后重新连接和订阅。Wi-Fi 正常但 MQTT 服务不可用时，持续重试，重连请求至少相隔 3 秒。
- MQTT 响应使用 QoS 1 非阻塞入队，SDK outbox 限额为 32 KiB；队列满或分配失败会记录警告。队列在普通断网期间保留，但消息仍受 SDK 过期时间限制，重启设备或重新配置 MQTT 会清空队列，不保证永久离线消息交付。
- MQTT 掉线不会主动停止录音。音频仍使用固定大小的 Ring Buffer，满时优先丢弃旧片段，不会无限积压。

实机回归步骤（需烧录后执行）：

1. 保存有效配置后关闭路由器，让设备经历超过 10 次失败，确认仍有退避重试日志；重新打开路由器，确认自动获取 IP、连接 MQTT，并能响应 `status`。
2. 保持路由器开启但暂停 DHCP，确认连接超时后继续重试；恢复 DHCP 后确认自动恢复。
3. 离线期间访问设备 AP 的配置页面，提交错误密码，确认验证超时后恢复原配置；再提交正确配置，确认保存并恢复 MQTT。首次配网失败时应仍可再次配网。
4. 仅关闭 MQTT 服务，确认音频继续发送且配置热点自动开启，可访问配置页面；恢复服务后确认热点自动关闭、重新订阅并可执行 `stop`。
5. 录音期间反复断开、恢复 Wi-Fi，观察堆内存无持续增长；确认 WebSocket 恢复发送，并且设备无需重启。

## 网页固件升级（OTA）

Flash 构建容量为 8MiB，采用两个各 2MiB 的应用分区。PSRAM 配置保持启用。`partitions.csv` 保持原 NVS（0x9000 / 24KiB）及 PHY（0xf000 / 4KiB）位置，新增 OTA 状态区（0x10000 / 8KiB），应用分区为 `ota_0`（0x20000）和 `ota_1`（0x220000），崩溃转储位于 0x420000。

### 首次迁移

旧的单 factory 分区固件不能直接通过网页迁移。先在 ESP-IDF 环境中编译并通过 USB 烧录完整工程（含 bootloader、分区表、初始 OTA 状态和应用），不执行 `erase-flash`，以保留原 NVS 配置：

```powershell
idf.py build
idf.py -p COMx flash monitor
```

已有 `sdkconfig` 需同步为 8MB Flash、启用 `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y`，并使用本项目的自定义分区表；本次修改已同步本地配置。迁移完成后，后续仅上传 `build/esp32_4mic_array_collector.bin`。不要上传 bootloader、partition-table、ZIP 或合并烧录包。建议发布时设置独立的项目固件版本，便于在设备概览辨认升级结果。

### 使用与故障处理

1. 登录管理页面，进入“固件升级”，选择本项目的应用 `.bin`，点击“上传并升级”。页面显示备用分区容量上限及上传进度；100% 仅表示上传完成，需等待设备校验结果。
2. 设备核对应用头、ESP32-S3 芯片标识、项目名及附带 SHA-256 校验信息，再停止录音，分块写入备用分区。接收完整文件后由 ESP-IDF 校验镜像，成功才切换启动分区并自动重启。SHA-256 用于完整性检查，不是发布者签名认证。
3. 升级期间 MQTT 控制命令返回失败；HTTP 管理服务在处理上传时暂不处理其他请求。成功重启后重新连接设备，刷新概览检查版本；Wi-Fi、MQTT 和登录配置保留。
4. 上传失败、连接断开或超时后不会切换到未校验固件，可重新上传；已停止的录音不会自动恢复，需重新发送 `start`。服务器接收总时限为 120 秒，单次接收使用 HTTP 服务默认超时，不支持断点续传。
5. 新固件完成本地服务初始化（配置、Wi-Fi、XVF3800 驱动、录音模块、HTTP 和 MQTT 客户端）后确认启动有效，不依赖外部 Wi-Fi/MQTT 服务在线。确认前发生崩溃或复位时，bootloader 回滚到上一有效固件。该检查不是端到端录音自检，也不覆盖确认后才出现的故障。首次 USB 烧录只有一个有效镜像，尚无旧 OTA 固件可回滚。

自动检查：`node --test tests/web_ota.test.cjs` 验证嵌入页面的文件限制、请求格式、进度与失败重试逻辑；`idf.py build` 检查编译与分区容量。

实机验收（需连接设备）：正常升级后验证新版本与 NVS 配置；上传错误项目、损坏或截断镜像及超过 2MiB 文件，确认拒绝；录音中升级并并发发送 MQTT 命令，确认录音停止且控制命令被拒绝；上传途中断网/断电后确认旧固件仍能启动；使用在启动确认前主动复位的测试固件验证回滚；最后验证升级后录音及 WebSocket 数据发送。

## MQTT 示例

```json
{"mid":"1","cmd":"start","url":"ws://192.168.4.250:10345/v1/record?id=test&segment=200&samplerate=16&bitrate=16&channel=1"}
```

`start` 的录音参数全部通过 `url` 的 query string 传递，MQTT JSON 不再包含顶层 `segment` 字段。`segment` 缺省为 200 ms，允许范围为 20–2000 ms；`samplerate`、`bitrate`、`channel` 的默认值分别为 16 kHz、16 bit、1（单声道），当前仅支持这些音频格式。`start` 仅在第一个 PCM binary message 成功发出后响应 `success`。

`status` 响应中的 `firmware-version` 和 `firmware-build-time` 分别表示 ESP32 当前运行的固件版本和编译时间（例如 `Dec 30 2026 14:05:09`），与设备配置页一致。`recorder-version` 仍表示 XVF3800 的版本。

`status` 响应包含 `recording`（当前是否录音）、`duration`（本次录音时长，整数秒）和 `segments`（本次录音成功发送的语音包数）。统计在每次 `start` 时重置，并在录音停止后保留到下一次录音开始。

```json
{"mid":"2","cmd":"set","parameters":[{"para":"LED_EFFECT","value":1},{"para":"LED_BRIGHTNESS","value":50}]}
```

当前 XVF3800 `set` 支持 `LED_EFFECT`、`LED_BRIGHTNESS`、`LED_SPEED`、`LED_COLOR`；ESP32 参数支持 `wifi-ssid` 与 `wifi-password`（可在同一个 parameters 数组中提交）。

## 系统校时与事件时间

设备每次通过 Wi-Fi 获取 STA IP 后，后台通过 SNTP 向 `ntp.aliyun.com` 校时。当前配置每小时重新同步一次，成功后产生 `time_synced` 事件。网络需允许 DNS 解析和 UDP 123 出站。校时不会阻塞录音或控制命令。

诊断 JSON 和 MQTT 控制响应增加 `timestamp_ms`，采用 UTC Unix 毫秒时间戳。展示北京时间时由服务端按 Asia/Shanghai 转换。示例为一条断线事件：

```json
{"type":"log","id":"3c22fb4a1b8f","uptime_ms":12500,"timestamp_ms":1767225612500,"event":"wifi_disconnected","value":200}
```

- `log` 使用事件发生时间，离线排队期间不随重连校时改变。首次校时前已排队的事件，可用本次启动的单调时钟回推。首次诊断连接后，事件和指标最多等待校时 5 秒，仍未同步时标准时间为 `null`，保留 `uptime_ms`。
- `metrics` 使用采样时间，控制响应和 `insights` 外层使用组包时间。Insights 内部记录沿用组件时间格式。
- `crash` 来自上次启动，无法确定崩溃发生时间时 `timestamp_ms` 为 `null`，另用 `reported_at_ms` 表示本次重启后的上报时间。

## 部署诊断

独立客户端 `diag-<设备ID>` 向 `mqtt://emqx-mqtt.office.uassist.cn:40012` 发布 UTF-8 JSON，主题为 `from/recorder/diag/<设备ID>`。设备 ID 沿用 12 位小写 STA MAC。控制面 MQTT 配置不影响诊断连接。当前使用明文 TCP，账号写入固件，网络侧可见凭据、设备信息和日志。请限制订阅权限并在可信网络使用。

| type | 内容 | 发送方式 |
| --- | --- | --- |
| log | 固定事件名、设备启动后的毫秒数及 value。wifi_disconnected 为断线原因码，wifi_connected 为 RSSI，send_failed 为实际返回字节数或错误码，ring_drop_oldest / ring_full 为丢弃的音频段时长（毫秒） | 事件触发，QoS 0，内存队列最多 32 条，满时丢新事件 |
| metrics | 内部堆可用、历史最低、最大连续块及 PSRAM 可用字节数，RSSI、录音状态、时长（秒）、成功包数、事件队列累计丢弃数 dropped 和复位原因 | 连接后及每 10 秒，QoS 0 |
| crash | 任务名、异常 PC（十进制）、崩溃固件 ELF 哈希标识及复位原因 | 重启后读取有效 Flash 转储，联网后 QoS 1 |
| insights | ESP Insights 元数据、启动信息、崩溃摘要、警告与错误日志、网络变量及堆和 Wi-Fi 指标 | QoS 1，连接后及每 10 秒请求发送，组件也可自行触发 |

`esp_insights` 通过组件管理器引入 `esp_diagnostics` 和 `esp_diag_data_store`。组件使用 RTC 缓冲，断电可能丢失。Flash 崩溃分区沿用 64 KiB，转储过大、掉电等情况可能只有复位原因。正常情况下 Insights 收到启动报告的 PUBACK 后清除转储。请为每个发布版本保存匹配的 ELF 文件，用于地址解析。QoS 1 消息可能重复。

服务端解码示例（Python，安装 `cbor2`）。固件已把 Insights 的三字节头拆出，frame 为 2 时是诊断数据，3 为元数据。

```python
import base64
import json
import cbor2

def decode_diag(payload):
    msg = json.loads(payload)
    if msg["type"] == "insights":
        msg["data"] = cbor2.loads(base64.b64decode(msg.pop("cbor_base64"), validate=True))
    return msg
```

已有构建目录升级时，请核对本地 sdkconfig 与 sdkconfig.defaults 末尾的诊断选项，尤其是 ESP_INSIGHTS_ENABLED、ESP_COREDUMP_ENABLE_TO_FLASH 和 ESP_INSIGHTS_COREDUMP_ENABLE。旧配置会覆盖默认值。实机验收可订阅 `from/recorder/diag/+`，断开并恢复 Wi-Fi，录音时停止 WebSocket 服务，检查断线原因、失败和恢复事件。在测试板上触发一次受控崩溃，重启后核对 crash 及 insights 中的崩溃摘要。
