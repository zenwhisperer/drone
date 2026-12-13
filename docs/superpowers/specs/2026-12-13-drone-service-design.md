# ESP-Drone S2 AB-only OTA + Service 模式 + Web 配置设计

- 日期：2026-12-13
- 硬件：ESP32-S2-Drone V1.2（ESP32-S2-WROVER，4 MB Flash，2 MB PSRAM）
- 代码基线：`espressif/esp-drone` master `9d5a4f8` + 本地 `dev`
- ESP-IDF：release/v5.5.6
- 决策：AB-only、不使用 factory；正常模式 APSTA + 3 路 Wi-Fi；Service 模式承载 Web 后台和 OTA；油门解锁；精选参数 Web 配置

---

## 1. 目标

1. **AB-only OTA**：4 MB Flash 双 `ota_0`/`ota_1` 槽，A/B 升级，失败自动回滚。
2. **正常飞行 Wi-Fi**：APSTA；SoftAP 继续给安卓 APP，STA 按 3 个保存的配置自动连接局域网。Wi-Fi 连接中/已连接使用不同 D9 灯效。
3. **Service 模式**：长按 SW1 进入；不启动飞控任务；提供 Web 后台（状态、Wi-Fi、PID/trim/飞行模式、OTA 上传）和 STA/AP 连接。
4. **正式解锁**：实现油门解锁/自动 disarm，移除 bench `forceArm`；解决当前 `systemIsArmed` 没有可靠来源的问题。
5. **Web 后台**：浏览器查看/修改精选参数和配置，不暴露完整 CRTP 参数 TOC 的任意写权限。
6. **可恢复**：A/B 回滚；两个槽都坏时 USB 救砖（AB-only 明确取舍）。

## 2. 非目标

1. 不实现 BLE OTA：ESP32-S2 无 Bluetooth/BLE。
2. 不使用 factory 分区；不做独立 OTA 固件。
3. 不在正常飞行时运行 HTTP 后台（节省 RAM/避免干扰）。
4. 不实现完整 CRTP 参数 TOC 的 Web 读写；只做精选配置。
5. 不实现安全启动/签名 OTA/Flash 加密（后续量产加固）。
6. 不改变飞控算法本身。

## 3. 约束

| 项目 | 现状/约束 |
|---|---|
| Flash | 4 MB；双 OTA 槽每槽 1.875 MiB，当前固件 888 KB |
| 正常模式 RAM | DIRAM 99.35%，free heap 约 48 KB；APSTA 会增加 Wi-Fi 开销 |
| Service 模式 RAM | 不启动飞控任务，HTTP/Wi-Fi 堆更宽裕 |
| 无线 | ESP32-S2 仅 2.4 GHz Wi-Fi，无 BT/BLE |
| 解锁 | 当前 `systemIsArmed = armed \|\| forceArm`，`armed` 从未被置 true；必须重做 |
| 无 factory | 双槽都坏/固件崩溃时只能 USB |

## 4. 分区（4 MB，无 factory）

```csv
# Name,     Type, SubType, Offset,   Size,     Flags
nvs,        data, nvs,     0x9000,   0x6000,
otadata,    data, ota,     0xf000,   0x2000,
phy_init,   data, phy,     0x11000,  0x1000,
wifi_cfg,   data, nvs,     0x12000,  0x6000,
ota_0,      app,  ota_0,   0x20000,  0x1e0000,
ota_1,      app,  ota_1,   0x200000, 0x1e0000,
storage,    data, spiffs,  0x3e0000, 0x20000,
```

- `wifi_cfg`：3 个 Wi-Fi 配置、OTA/Web 认证密码、`active_flight_slot`、精选配置（PID/trim/飞行模式）。
- `storage`：预留（如后续 Web 资源外置/日志）。
- `otadata`：A/B 启动与回滚。

构建配置：

```text
CONFIG_ESPTOOLPY_FLASHSIZE_4MB=y
CONFIG_PARTITION_TABLE_CUSTOM=y
CONFIG_PARTITION_TABLE_CUSTOM_FILENAME="partitions_ota_ab.csv"
CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y
```

## 5. 启动模式

```text
app_main()
  ├─ 消费一次性 ota_mode 标志
  │    └─ 是 → serviceModeStart()
  │            ├─ 不启动电机/传感器/飞控任务
  │            ├─ Wi-Fi APSTA：3 路 STA 自动连接 + SoftAP 回退
  │            ├─ HTTP Web 后台 + OTA
  │            └─ 上传/配置完成 → 重启（标志已在启动时消费）
  │
  └─ 否 → 正常飞行
           ├─ Wi-Fi APSTA：3 路 STA 自动连接 + SoftAP
           ├─ 飞控任务/传感器/电机
           └─ 不启动 HTTP 后台
```

### 5.1 进入 Service 模式

两种入口，均只在**未解锁且电机实际停转**时生效：

- **长按 SW1 3 秒**（硬件实测 SW1 接 GPIO0；固件同时检查 GPIO0/GPIO1 以兼容文档差异）。
- **CRTP 参数 `system.service=1`**：从 cfclient/脚本/局域网写入；固件每 100 ms 轮询，满足条件后写 NVS 标志并重启。`tools/service_enter.py` 提供 PC 端一行命令入口。
- 安全门控：`systemIsArmed() == false` 且 `motorsAreIdle()`；解锁状态机本身已保证 1 秒零油门才落锁，所以不再单独做 2 秒油门计时。若收到请求时已解锁或电机未停，参数被丢弃并打印警告。
- 满足后写 NVS `ota_mode=1`，`esp_restart()`。
- `app_main` 读取并立即清除标志；一次性，断电不会卡在 Service 模式。
- SW1 保留为故障备份；命令入口用于 LAN/APP 场景，避免必须按键。

### 5.2 退出 Service 模式

- 标志在进入 Service 模式时已消费，不需要额外清除。
- 上传成功：`esp_ota_set_boot_partition(update_slot)`，重启进入新槽。
- 页面“重启回飞行”：`esp_restart()`，进入当前有效槽。
- 断电：下一次启动直接回飞行固件；未完成的 OTA 槽不影响当前槽。
- 无 factory：固件损坏时 USB 救砖。

## 6. 正式解锁逻辑

移除 `forceArm` bench 旁路，改为真实状态机：

```text
Power on: armed = false
正常模式:
  APP 先发 thrust == 0（unlock thrustLocked）
  收到 thrust > 0 且 !thrustLocked → systemSetArmed(true)
  thrust == 0 持续 1 秒 → systemSetArmed(false)
  遥控失联 > 500 ms / 2 s → thrust 0 → disarm
  急停 / 低电量严重 / 传感器自检失败 → disarm
Service 模式: armed 强制 false；不初始化电机
```

- `systemIsArmed()` 只返回 `armed`（删除 `forceArm`）。
- `stabilizerTask` 的 `powerStop()` 门控继续使用 `systemIsArmed()`。
- OTA 入口互锁使用 `!systemIsArmed()` + 电机实际停转 + 油门 0。
- 不再需要修改安卓 APP；现有 APP 的油门滑块即可解锁。
- 若后续要显式 arm 按钮，可加 CRTP 参数/Web 按钮；本期不做。

## 7. Wi-Fi 管理（正常 + Service）

### 7.1 3 路 STA 配置

`wifi_cfg` NVS 保存 3 条：

```c
typedef struct {
    char ssid[33];
    char password[65];
    uint8_t priority;   // 0 = highest
    bool enabled;
} wifi_profile_t;
```

- Web 后台可增删/启用/调整优先级；保存后立即生效。
- 正常模式启动时扫描并按优先级连接第一个可用网络；失败重试/尝试下一个。
- 连接成功后后台维护重连；断开后自动重连当前网络，失败再按优先级切换。
- 正常模式 Wi-Fi 使用 **APSTA**：SoftAP 保留给安卓 APP；STA 用于局域网。
- Service 模式同样 APSTA：SoftAP 回退 + STA；便于 Web/OTA 访问。
- **已解锁时禁止扫描/切换 STA**：避免扫描占走单射频导致 SoftAP 控制链路丢包；掉线后等落地再重连，现有 STA 连接保持不动。
- OTA 上传期间暂停扫描/连接；上传结束后重启或恢复。
- Wi-Fi 驱动使用 `WIFI_STORAGE_RAM`，并在启动前清空持久化 STA 配置；`GOT_IP` 时校验 SSID 必须属于已保存的启用配置，否则断开。
- 全部配置被禁用时进入 OFF（D9 灭），不是错误快闪。

### 7.2 LED 状态（D9）

| D9 状态 | 含义 |
|---|---|
| 灭 | 无 STA（仅 SoftAP） |
| 慢闪（500 ms 亮/500 ms 灭） | 正在扫描/连接 STA |
| 常亮 | STA 已连接 |
| 快闪（100 ms） | Web/OTA 上传中 |
| 三短闪循环 | Wi-Fi 配置错误/连接失败 |

- D6 电源常亮；D7 系统心跳/就绪；D8 充电/低电量。
- 正常模式不再用 D9 表示 UDP 流量；APP 链路由 APP 自己显示。若必须保留 UDP 指示，用 D7 短闪，但默认不做。

### 7.3 Service 模式 Wi-Fi

- 启动 APSTA：SoftAP `ESP-DRONE-OTA_XXXXXX`（密码 `12345678`）+ STA 自动连接。
- STA 掉线：SoftAP 保持可用，HTTP 页面 `192.168.43.42` 仍可访问；后台自动重连。该地址沿用安卓 APP 硬编码的 `192.168.43.42`，不要改成 192.168.4.1。
- **STA 已连接时，HTTP 同时监听在 STA IP 上**（例如 `10.40.1.171:80`），PC/局域网可直接 OTA，不必切换 Wi-Fi。
- 无配置/失败：通过 SoftAP 根页面 `http://192.168.43.42/` 的 Wi-Fi 表单配置 3 路 STA。
- STA 成功：串口打印 `WIFI_MGR: STA IP: x.x.x.x`；Web 页面和 `/api/status` 也可查看状态。
- Wi-Fi 配置也可直接写入 `wifi_cfg` NVS（开发/批量烧录用）；网页保存时会保留同 SSID 的旧密码。

## 8. Web 后台（Service 模式）

### 8.1 运行位置

- 仅在 Service 模式运行；正常飞行模式不启动 HTTP 服务器。
- Service 模式不初始化飞控任务，HTTP/Wi-Fi 可用堆更宽裕。
- 单页 HTML/CSS/JS 用 ESP-IDF `EMBED_FILES` 嵌入固件，不依赖 SPIFFS；`storage` 预留。
- HTTPD 任务栈设为 **16 KB**：cJSON 打印浮点会走 newlib `sprintf/_dtoa_r`，6/10 KB 实测会栈溢出并损坏线程 TLS；Service 模式空闲堆约 44 KB，16 KB 可接受。

### 8.2 页面/接口

- `GET /`：单页仪表盘
  - 固件版本、运行槽、`ota_0/ota_1` 状态；
  - 电池电压、Wi-Fi STA 状态/IP、堆内存；
  - Wi-Fi 3 路配置；
  - PID/trim/飞行模式配置；
  - OTA 上传；
  - “重启回飞行”。
- `GET /api/status`：JSON 状态，包含 `version`、`free_heap`、`wifi_state`、`battery`（`valid`、`voltage_v`、`voltage_mv`、`percent`、`low`、`critical`）、`slot`（运行槽 0/1）、`active_flight_slot`（自检后写入的已确认槽）、`running_partition`。
- `GET /api/battery`：独立的电池状态接口，字段同 `status.battery`；Service 模式首次调用时初始化 ADC 并读取 GPIO2（`VBAT/2`）。
- `GET/POST /api/wifi`：读取/保存 3 路 Wi-Fi（优先级、启用、SSID/密码）。密码写入后不回显；密码留空表示保留同 SSID 旧密码。保存后先返回 HTTP 200，延迟 1 秒再断开 STA 并按新配置重连，避免浏览器把成功保存误报为网络失败。
- `GET/POST /api/config`：精选配置（PID/trim/飞行模式/认证密码）。
- `POST /api/ota`：原始二进制上传（`application/octet-stream`），写非活动槽。
- `POST /api/reboot`：重启回飞行。
- `POST /api/boot`：手动选择 `ota_0/ota_1`（恢复用）。
- Basic Auth：`admin` / 默认 `espdrone`；所有接口需要认证，401 带 `WWW-Authenticate`。
- 上传进度由浏览器 XHR 显示；OTA 写入期间喂 WDT。
- 测试脚本：`tools/test/test_web_api.py`（默认安全用例；`--negative-ota` 才执行会擦写备用槽的拒绝测试）。

### 8.3 电池

- 硬件：1S LiPo，GPIO2/ADC1 测量 `VBAT/2`；恢复固件后固件再乘 2。
- 百分比曲线沿用 PM 代码：3.00 V = 0%，4.10 V = 90%（每 10% 一档，段内线性插值）；`low` = 电压 < 3.20 V，`critical` = 电压 < 3.00 V。
- 正常飞行模式：`pmTask` 启动后打印一次 `PM: Battery x.xx V (yy%)`；`pm.vbat`/`pm.batteryLevel` 仍可通过 CRTP 日志读取。
- Service 模式：`/api/battery` 直接初始化 ADC 读取，不启动 PM 任务。
- 若读到约 2.5 V 且电池未接，通常是 USB 5 V 经分压后的值，不代表真实电池；需用万用表确认电池连接和电压。

### 8.4 精选配置范围

**可写：**

- 3 路 Wi-Fi（SSID/密码/优先级/启用）。
- PID：
  - 姿态环 roll/pitch/yaw 的 kp/ki/kd；
  - 速率环 roll/pitch/yaw 的 kp/ki/kd。
- Trim：roll/pitch 角度补偿。
- 飞行模式：最大 roll/pitch 角度、最大 yaw 速率、最大/最小推力、X/Plus 模式。
- Web/OTA 管理密码。

**应用方式（Task 6）：**

- `main` 在正常启动、飞控任务创建前从 NVS 读取配置，用堆分配 `flight_config_t` 并通过只读指针交给飞控；不新增静态 `drone_config_t`。
- PID kp/ki/kd 在 `attitudeControllerInit()` 中覆盖姿态环/速率环 PID 对象；现有 `pid_attitude`/`pid_rate` CRTP 参数同步反映。
- trim 作为姿态期望角偏移，在 `controllerPid()` 中只加到送入 PID 的局部期望角（不修改持续累加的 `attitudeDesired`），并夹到 `max_angle`；只影响角度/位置模式，纯 rate 模式不受影响。
- `max_angle`/`max_yaw_rate`/`max_thrust`/`min_thrust` 在 CRTP commander 解码时夹紧；低于 `min_thrust` 的油门输出 0，保持解锁门控语义。
- `x_mode` 在 commander 初始化时映射到 X/Plus `yawMode`；运行期 `flightmode.yawMode` 参数仍可覆盖。

**只读：**

- 固件版本、运行槽、芯片/Flash、堆内存、电池电压、Wi-Fi 状态。
- 完整 CRTP 参数 TOC 不通过 Web 暴露；如需高级调试继续用 cfclient。

**持久化：**

- 写入 `wifi_cfg` NVS；飞行固件启动时加载并应用到 PID/trim/飞行模式。
- 不在 Service 模式初始化完整飞控；只读写配置存储。

## 9. A/B OTA

- 正常/Service 模式都识别当前槽：`slot`（运行槽）和 `active_flight_slot`（自检通过后写入的已确认槽）。
- Service 模式上传目标：优先取 `active_flight_slot` 的另一个槽；若该槽等于运行槽或标记缺失，用 `esp_ota_get_next_update_partition(NULL)` 兜底。
- 上传镜像检查：
  - **先读前 512 字节并校验应用描述符，再调用 `esp_ota_begin()`**，避免非镜像上传擦除备用槽；
  - 应用描述符 `project_name == "ESPDrone"`（有界字符串比较）；
  - `version` 包含 `ota`（`PROJECT_VER` 如 `1.1.0-ota`，有界查找）；
  - `esp_ota_end` 再做完整镜像校验（magic/checksum/长度）。
- 运行镜像处于 `ESP_OTA_IMG_PENDING_VERIFY` 时拒绝 OTA，必须先正常重启/自检确认，避免在 fallback 未确认时覆盖唯一回退槽。
- `esp_ota_end` 后 `esp_ota_set_boot_partition(update_slot)`，重启。
- 新固件启动后：
  - 自检成功（`systemWaitStart()` 返回）→ 先 `esp_ota_mark_app_valid_cancel_rollback()`，成功后再写 `active_flight_slot`；
  - 自检失败且运行槽为 pending → `esp_ota_mark_app_invalid_rollback_and_reboot()` 自动回滚；
  - 崩溃/未 mark valid → bootloader 在下次复位回滚旧槽。
- 实测：`ota_0 ↔ ota_1` 双向切换、掉电/硬复位后保持新槽、损坏镜像被拒绝。
- 已知限制：被拒绝的上传在 `esp_ota_begin` 后可能已擦除非活动槽的部分内容；拒绝后建议再做一次成功 OTA 恢复备用槽。两个槽都无效 → USB 救砖。

## 10. 正常模式与 Service 模式对比

| 项目 | 正常飞行模式 | Service 模式 |
|---|---|---|
| 飞控任务 | 运行 | 不运行 |
| 电机/传感器 | 初始化 | 不初始化 |
| Wi-Fi | APSTA + 3 路 STA 自动连接 | APSTA + 3 路 STA |
| HTTP 后台 | 不启动 | 启动 |
| LED D9 | STA 连接中/已连接 | 同左 + 上传快闪 |
| OTA 上传 | 不支持（需进 Service） | 支持（SoftAP 或 STA IP） |
| 参数配置 | 不支持（需进 Service） | 支持（SoftAP 或 STA IP） |
| 进入 Service | SW1 3 秒 / `system.service=1` / 复位 | — |
| 退出 | — | 重启回飞行 |

## 11. 内存可行性（Go/No-Go）

当前 Task 6 固件实测：

- 静态 DIRAM：剩余 **512 B**（`.bss` 71,584 B，`.data` 20,816 B）。低于最初 2 KB 建议，是已知硬化项；Service 的 `drone_config_t`、HTTPD 16 KB 栈、Wi-Fi 3 路 profiles 都在堆上。
- 正常飞行模式：Free heap **36,364 B**（APSTA + 3 路配置管理器 + D9 + Service 入口任务），≥20 KB。
- Service 模式：`Free heap after HTTP start` **45,364 B**（含 HTTPD 16 KB 栈），≥20 KB。
- App 镜像：**1,008,192 B**；AB 槽 1,875 KiB，余量约 49%。
- 结论：runtime gate 通过；静态余量紧，后续任务不得再加大块静态缓冲，配置运行时使用堆或现有全局。
- 后续若静态余量不足：把 `wifi_manager` 的 301 B profiles 等小静态块移到堆；不要缩减飞控任务栈。
- PSRAM 当前未启用；不是默认方案。

## 12. 测试/验收

1. USB 烧录 AB 分区，`ota_0` 启动，`stabilizerTest=1`、`Ready to fly`。
2. 油门解锁：先 0 再轻推，电机转；油门 0 1 秒后 disarm；失联自动 disarm。
3. 正常模式 APSTA：SoftAP 可连 APP；STA 连接到 3 路配置中的优先网络；D9 慢闪→常亮。
4. 断开 STA：D9 回到慢闪；自动重连/切换下一个网络。
5. 长按 SW1：仅在 disarm + 油门 0 + 电机停转时进入 Service；飞行中忽略。
6. Service 模式：APSTA、Web 页面可访问；Wi-Fi 配置保存/切换；PID/trim/飞行模式保存。
7. Web 认证：错误密码 401；正确密码可读写。
8. OTA：上传新固件到非活动槽，重启正常；A/B 交替；`active_flight_slot` 正确。
9. 上传损坏镜像：拒绝；当前固件不变。
10. 上传启动即崩溃镜像：bootloader 回滚旧槽。
11. OTA 中断电：当前槽启动；重新进入 Service 重试。
12. Service 模式 STA 掉线：SoftAP 仍可访问；HTTP 重试。
13. 低电压：警告/拒绝；USB-only 强制更新。
14. 双槽损坏：USB 救砖流程。

### 12.1 已执行验证（2026-12-13）

- 主机测试：`arm_state`、`wifi_profile` 全部 PASS。
- Service 命令入口：PC 发送 `system.service=1`，串口 `service command received` → `SERVICE MODE`。
- LAN OTA：`10.40.1.171/api/ota` 上传 1,002,976 B，约 8.5 秒；`ota_0 ↔ ota_1` 双向切换。
- OTA 回滚确认：新槽自检后打印 `active flight slot N` + `OTA image confirmed on ota_N`；硬复位后仍从新槽启动。
- 损坏镜像：非镜像/末字节翻转镜像均返回 400，运行槽不变；随后成功 OTA 恢复备用槽。
- Web API：`tools/test/test_web_api.py` 安全用例 22/22 PASS；`--wifi-save` 24/24 PASS；非镜像/损坏镜像拒绝路径 PASS（非镜像复测时未进入 esp_ota_begin）。
- Web 根页面、Basic Auth 401、错误密码 401、malformed JSON 400、4 路 Wi-Fi 400。
- 配置 POST 往返一致；Wi-Fi POST 先返回 200，延迟 1 秒断开 STA，随后自动重连。
- `POST /api/boot {"slot":1}` 切换并重启成功。
- Task 6：默认配置启动日志 `angle=30.0 yaw=90.0 thrust=1000-60000 trim=0.0/0.0 x=1`，PID `att 5.30/5.30/6.00 rate 190/190/120`；写入自定义配置后日志为 `angle=20.0 yaw=60.0 thrust=1500-50000 trim=3.0/0.0 x=0`、PID `att 7.50/5.30/6.00`；恢复默认后再次验证。
- Task 6：越界配置 `max_angle=46` 被 API 400 拒绝且配置不变；硬复位后从 `ota_1` 启动并重新应用配置。
- 最终审查修复：arm 状态只在 stabilizer 任务用统一毫秒时基更新（双时基 bug 已移除）；已解锁时禁止 STA 扫描/切换，OTA 期间暂停扫描；非镜像上传在前 512 字节校验阶段被拒绝，串口无 `writing to ota_x`；自检失败对 pending 镜像自动回滚；构建/烧录脚本拒绝非 AB 的 `sdkconfig`。
- 最终 Web API：27/27 安全用例、29/29 含 Wi-Fi 保存；损坏镜像拒绝路径 PASS；非镜像 400 且未擦除备用槽。
- 全片擦除 + 重新烧录 + `wifi_cfg` 恢复 PASS；`flash_bootstrap.sh --erase --yes` 实测。
- 实时 arm（低推力 1200）：`Armed=1` → 零油门约 1.1 s `Armed=0` → 再解锁 → 失联约 1 s `Armed=0`；同时打印 `radio gated while armed/paused`。
- 限速 OTA 到 `ota_1` 中途硬复位：重启仍从 `ota_0` 启动，未完成槽未被选择，随后成功 OTA 修复。
- 临时构建 `pass=false` 失败镜像写入 `ota_0`：启动后自动回滚到 `ota_1`，随后修复 `ota_0`。
- Wi-Fi 多配置回退：不存在的高优先网络被跳过，连接次优先 `@YJ`。
- 未做：真实物理断电（当前用硬复位模拟）、低电压 OTA、D9 视觉状态、两个真实 2.4 GHz SSID 间切换、全部禁用后的 D9 灭灯确认。

## 13. 风险/待确认

1. **内存**：APSTA + Web/OTA 是最大风险；先做编译/起步内存验证。不达标按第 11 节顺序处理，不静默降级。
2. **无 factory**：固件损坏只能 USB；用户已接受 AB-only。
3. **正式解锁行为变化**：双时基已修，但还需 props-off 的实时秒表复测和首飞验证。
4. **Web 配置持久化**：已在正常启动前应用；仍需带桨飞行确认 PID/trim 方向。
5. **3 路 Wi-Fi 自动切换**：已加 armed 时禁止扫描、OTA 时暂停扫描、SSID 白名单；仍需两个额外 2.4 GHz SSID 做实网切换测试。
6. **D9 灯效**：上传 100 ms 快闪和连接瞬间的即时切换尚未实现；当前用连接/连接中/错误三态。
7. **安全**：Basic Auth 默认密码；`/api/config` 会回显密码；SSID 用 innerHTML 渲染；无 CSRF token；量产前应改为只写密码、安全渲染和 Origin/Token 校验。
8. **内存**：静态 DIRAM 仅剩 512 B；后续不得新增静态大缓冲。
9. **低电压/电池**：Service 模式状态页无电池电压，OTA 无低电压拒绝；需硬件 PM 接入后补。

## 14. 实施顺序

1. **只编译内存可行性**：加入 OTA/HTTP/Wi-Fi APSTA 骨架，测静态 DIRAM/堆；Go/No-Go。
2. AB 分区 + 4 MB 配置 + USB 首次烧录脚本。
3. 正式解锁状态机（移除 `forceArm`），台架验证。
4. Wi-Fi manager：3 路配置、自动连接/切换、D9 灯效。
5. Service 模式：SW1 入口、APSTA、HTTP 骨架、重启回飞行。
6. Web 后台：状态、Wi-Fi、PID/trim/飞行模式、OTA。
7. A/B 升级/回滚/断电/USB 救砖测试。
8. 文档、脚本、验收记录。
