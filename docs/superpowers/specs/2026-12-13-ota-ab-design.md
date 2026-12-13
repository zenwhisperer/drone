# ESP-Drone S2 AB-only Wi-Fi OTA 设计

> **已被 `2026-12-13-drone-service-design.md` 取代。** 新设计在此基础上增加了正常模式 APSTA + 3 路 Wi-Fi、Service Web 后台、正式解锁和 LED 状态；AB-only OTA 细节仍可参考本文。

- 日期：2026-12-13
- 硬件：ESP32-S2-Drone V1.2（ESP32-S2-WROVER，4 MB Flash，2 MB PSRAM）
- 代码基线：`espressif/esp-drone` master `9d5a4f8` + 本地 `dev`
- ESP-IDF：release/v5.5.6
- 方案：**AB-only**，不使用 factory 分区；OTA 服务放在飞行固件的独立 OTA 模式中

---

## 1. 目标

1. 使用 4 MB Flash 的 `ota_0` / `ota_1` 双槽，飞行固件 A/B 交替升级，支持失败自动回滚。
2. 飞行器进入 OTA 模式后，以 **Wi-Fi STA** 连接局域网；PC/手机在同一局域网通过浏览器上传新固件。
3. STA 不可用时回退 SoftAP 配置/OTA 页面；首次使用可通过配置门户写入局域网 SSID/密码。
4. OTA 模式与正常飞行模式分离：OTA 模式不启动飞控任务、不驱动电机，避免干扰。
5. 不引入 factory 分区；如果两个槽都损坏，使用 USB 重新烧录（明确接受的取舍）。

## 2. 非目标

1. 不实现 BLE OTA：ESP32-S2 没有 Bluetooth/BLE。
2. 不让正常飞行模式使用 STA；飞行仍使用现有 SoftAP + APP。STA 只用于 OTA 模式。
3. 不实现 factory 独立恢复固件；没有“飞行固件损坏但还能按键进入 OTA”的硬件级恢复，USB 是最终救砖通道。
4. 不实现安全启动/签名 OTA/Flash 加密（后续量产加固）。
5. 不改变飞控算法、PID、传感器驱动。

## 3. 约束

| 项目 | 现状 |
|---|---|
| Flash | 模块 4 MB；当前 2 MB 单 app 分区，需要重新分区 |
| 飞行固件 | 888 KB；DIRAM 99.35%，free heap 约 48 KB |
| 无线 | ES32-S2 仅 2.4 GHz Wi-Fi，无 BT/BLE |
| OTA 代码位置 | 飞行固件内（AB-only），但只在 OTA 模式初始化/Wi-Fi 联网/HTTP |
| 飞行固件损坏 | USB 重新烧录（无 factory） |

## 4. 分区设计（4 MB，无 factory）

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

- 每个飞行槽 **1.875 MiB**（1966 KB）；当前 888 KB，余量约 2.2 倍。
- `wifi_cfg` 独立 NVS：保存 STA SSID/密码、OTA Basic Auth 密码、`active_flight_slot`。
- `otadata`：A/B 启动选择和回滚记录；本方案不清 otadata。
- `storage`：预留。

构建配置：

```text
CONFIG_ESPTOOLPY_FLASHSIZE_4MB=y
CONFIG_PARTITION_TABLE_CUSTOM=y
CONFIG_PARTITION_TABLE_CUSTOM_FILENAME="partitions_ota_ab.csv"
CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y
```

首次切换分区需 USB 全片擦除/烧录一次。

## 5. 两种启动模式

`main.c` 在初始化飞控前决定启动路径：

```text
app_main()
  ├─ 读取 OTA 模式标志（NVS/RTC）
  │    └─ 是 → otaModeStart()
  │            ├─ 不初始化电机/传感器/飞控任务
  │            ├─ Wi-Fi STA 连接局域网；失败则 SoftAP
  │            ├─ HTTP OTA 服务器
  │            └─ 上传完成 → 设置启动槽 → 清标志 → 重启
  │
  └─ 否 → platformInit() + systemLaunch()（正常飞行）
```

### 5.1 进入 OTA 模式

**主入口：正常运行时长按 SW1（GPIO1）3 秒**

- **互锁条件**（不依赖 `systemIsArmed`）：
  - 目标油门 `control.thrust == 0` 持续至少 2 秒；
  - 四个电机实际输出为 0（`motorsAreIdle()`/最近 `motor_ratios` 全 0）；
  - 没有急停/失控状态；
  - 满足以上条件才允许长按触发；飞行中或电机未停转时忽略。
- 说明：当前官方固件的 `systemIsArmed()` 实际上没有可靠的解锁来源（`armed` 从未被置 true，只有 bench `forceArm` 是 true），因此 OTA 入口不能用它作为互锁。`forceArm`/正式解锁逻辑是独立的飞行安全问题，不在本 OTA 设计范围内；OTA 用“电机确实停转 + 油门 0”作为安全条件。
- 触发后向 NVS 写入 `ota_mode=1`，调用 `esp_restart()`。
- 重启后 `app_main` **读取并立即清除**标志，进入 OTA 模式；该标志是一次性的，断电不会让设备卡在 OTA 模式。
- 该路径不需要额外硬件，适合当前复刻板。

**可选入口：GPIO13 上电检测**

- 如果板子能引出 GPIO13（摄像头 VSYNC），可在 `app_main` 读取 GPIO13；上电时按住接地则直接进入 OTA 模式。
- 这不是 bootloader 级 factory-reset，只是飞行固件启动时的模式选择；飞行固件损坏时仍然无效。

**没有 factory 的取舍**

- 如果飞行固件无法启动/崩溃，设备无法自行进入 OTA 模式；只能 USB 重新烧录。
- A/B 回滚只保护“新镜像启动失败”的情况，不保护双槽都损坏/bootloader 损坏。
- 这是 AB-only 方案明确接受的代价。

### 5.2 OTA 模式退出

- 上传成功：清除 `ota_mode` 标志，`esp_ota_set_boot_partition(update_slot)`，重启。
- 上传失败/取消：保留 OTA 模式，页面提供“重启回飞行”按钮；重启后标志已被消费，正常进入飞行。
- OTA 模式断电：标志在进入 OTA 模式时已被清除，重新上电启动当前飞行固件；不会卡在 OTA 模式。未完成的非活动槽不会影响当前槽，用户可再次长按 SW1 重试。

## 6. OTA 模式 Wi-Fi 行为

OTA 模式使用 **APSTA**：SoftAP 始终作为回退/配置入口，STA 尝试连接局域网。这样可以覆盖“STA 启动失败”和“STA 连接后掉线”两种情况，避免 OTA 模式失联。

1. 初始化 `wifi_cfg` NVS，读取 STA SSID/密码。
2. 启动 SoftAP：`ESP-DRONE-OTA-XXXX`，密码 `12345678`；HTTP 服务器监听 `192.168.4.1`。
3. 有 STA 配置：以 `WIFI_MODE_APSTA` 尝试连接局域网，最多 15 秒；DHCP 成功后串口打印 STA IP，HTTP 同时监听 STA 接口。
4. STA 连接成功但之后掉线：
   - SoftAP 保持可用，HTTP 页面仍可通过 `192.168.4.1` 访问；
   - 后台自动重连 STA；不切换 Wi-Fi 模式，不重启；
   - 上传中断则页面提示重试。
5. 无配置或 STA 一直失败：
   - 用户连接 `ESP-DRONE-OTA-XXXX`，通过 `/wifi` 页面写入 LAN SSID/密码；
   - 保存到 `wifi_cfg` 后自动重试 STA；
   - 仍可通过 SoftAP 上传 OTA（局域网不可用时的回退）。
6. 正常飞行模式的 SoftAP/UDP 代码不会在 OTA 模式初始化，避免端口/任务冲突。

> APSTA 的内存开销高于单 STA/单 AP；如果编译验证发现内存不足，降级策略是“STA 连接成功后关闭 AP，掉线时再开启 AP”，但会牺牲一点可恢复性。

## 7. OTA HTTP 服务

### 7.1 页面/接口

- `GET /`：状态页
  - 当前运行槽、`ota_0/ota_1` 有效性/版本；
  - 电池电压、Wi-Fi STA 状态；
  - 文件选择 + 上传按钮；
  - `/wifi` 配网入口；
  - “重启回飞行”按钮。
- `POST /update`：
  - 浏览器 JS 以 `application/octet-stream` 原始二进制 POST，避免 multipart 解析；
  - 服务器：Basic Auth → 检查 Content-Length → `esp_ota_begin()` → 循环 `httpd_req_recv` + `esp_ota_write` → `esp_ota_end` → `esp_ota_set_boot_partition(update_slot)` → 清 OTA 标志 → 2 秒后重启。
- `GET/POST /wifi`：配置 STA SSID/密码。
- `POST /boot`：手动选择 `ota_0/ota_1` 启动（恢复用）。
- `GET /status`：JSON 状态。
- 上传目标槽：读取 `wifi_cfg.active_flight_slot`，更新另一个槽；缺失时用 `esp_ota_get_next_update_partition(NULL)` 兜底。

### 7.2 安全与电源

- Basic Auth：`admin` / 默认 `espdrone`；首次启动串口打印提示；`/wifi` 可修改，保存到 `wifi_cfg`。
- 镜像契约：
  - 首字节 `0xE9`；
  - `esp_app_desc_t.project_name == "ESPDrone"`；
  - `version` 包含 `ota` 标记（飞行固件 `PROJECT_VER` 设置为如 `1.1.0-ota`）；
  - 不满足则拒绝。
- 电源：GPIO2 ADC 读电池电压（×2）；低于 3.5 V 默认拒绝；页面提供“强制更新”供 USB-only 台架使用。
- OTA 写入期间定期 `esp_task_wdt_reset()`。
- OTA 模式不初始化电机/传感器/飞控任务。

### 7.3 状态指示

- 复用 D7/D8/D9：
  - OTA 模式：慢闪；
  - STA 已连接：常亮/双闪；
  - 上传中：快闪；
  - 失败：错误闪烁。
- 串口 115200 打印 IP、上传进度、错误。

## 8. 飞行固件改动

1. **构建配置**
   - 4 MB Flash、`partitions_ota_ab.csv`、`CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y`；
   - 关闭当前 bench `forceArm=true` 临时补丁，OTA 功能单独分支开发。

2. **启动有效性**
   - `systemTask` 完成自检、`systemStart()` 成功后：
     ```c
     esp_ota_mark_app_valid_cancel_rollback();
     ```
   - 将当前槽（0/1）写入 `wifi_cfg.active_flight_slot`。
   - 如果关键传感器自检失败，调用 `esp_ota_mark_app_invalid_rollback_and_reboot()`，让新镜像回滚到旧槽，而不是停留在不可飞状态。
   - 新镜像启动失败 → bootloader 按 otadata 自动回滚到旧槽；旧槽仍可再次进入 OTA 模式。

3. **OTA 模式入口**
   - 长按 SW1（GPIO1）3 秒，仅在未解锁、油门 0 持续 1 秒以上时有效；
   - 写 `ota_mode=1` 到 NVS，重启；
   - 可选 GPIO13 上电电平检测。

4. **OTA 代码组织**
   - 放在独立组件 `components/ota_mode/`，只链接 ESP-IDF 组件（Wi-Fi/HTTP/OTA/NVS），不依赖飞控模块；
   - `main.c` 在飞控初始化前分支；
   - 正常飞行模式不调用 `httpd_start`/Wi-Fi STA，OTA 相关动态内存只在 OTA 模式分配。

5. **A/B 回滚**
   - `otadata` 不清空；
   - 新飞行镜像必须 `mark_app_valid`，否则 bootloader 自动回到旧槽；
   - 两个槽都无效时只能 USB。

## 9. 首次部署与流程

### 9.1 首次 USB 部署

1. 构建 4 MB AB 分区飞行固件。
2. USB 全片擦除并烧录 bootloader、分区表、`ota_0` 飞行固件；`otadata` 为空时 bootloader 默认启动 `ota_0`。
3. 飞行固件正常启动、自检、`mark_app_valid`、写入 `active_flight_slot=0`。
4. 长按 SW1 进入 OTA 模式，配置 STA 或使用 SoftAP，浏览器上传新固件 → 写入 `ota_1` → 重启。
5. 新固件启动并 mark valid；`active_flight_slot=1`。下次 OTA 写回 `ota_0`。

### 9.2 正常 OTA

1. 未解锁、油门 0，长按 SW1 3 秒 → 自动重启进 OTA 模式。
2. STA 连接局域网；串口/mDNS 获取 IP。
3. PC/手机同 LAN 打开 `http://<ip>/`，上传 `ESPDrone.bin`。
4. 写入非活动槽、设置启动、重启。
5. 新固件自检成功；失败自动回滚旧槽。

### 9.3 恢复

- 新镜像失败：bootloader 自动回滚旧槽（A/B）；旧槽可再次进入 OTA。
- 两个槽都无效/飞行固件崩溃：USB 重新烧录。
- OTA 中断电：非活动槽不完整，当前槽仍可启动；重新进入 OTA 重试。
- OTA 模式 Wi-Fi 配网失败：SoftAP 回退。

## 10. 内存可行性（关键）

- 当前飞行固件 DIRAM 99.35%、free heap 约 48 KB。
- OTA 代码会增加 Flash 约 30–80 KB（槽 1.875 MiB 足够）。
- 正常飞行模式不初始化 HTTP/Wi-Fi APSTA，动态内存只在 OTA 模式分配；但 `esp_http_server`/Wi-Fi 的**静态数据**可能增加 DIRAM。
- 第一步实现前先做一次**只编译不烧录**的内存验证：
  - 在飞行固件中加入 `ota_mode` 组件和 `esp_http_server` 链接；
  - 看 `idf.py size` 的 DIRAM 剩余和镜像大小；
  - OTA 模式下不启动飞控任务，运行时堆会比正常飞行模式宽裕；仍要留至少约 20 KB 给 HTTP/Wi-Fi 缓冲。
- **Go/No-Go 标准**：
  - 静态 DIRAM 不能为负，且建议保留 ≥ 2 KB 安全余量；
  - OTA 模式启动后 free heap ≥ 20 KB；
  - 如果达不到：先按顺序尝试（1）去掉 mDNS/非必要页面、缩小缓冲区、AP 掉线再开（2）用 PSRAM 存放 OTA HTTP/OTA 缓冲（不用于飞控任务，需验证飞行时序）（3）**停下来向你汇报并确认是否退回 factory C**。
- PSRAM 当前未启用；它是 AB-only 内存不足时的备选，不是默认方案。若启用，只允许 OTA 模式的缓冲/堆使用，不能改变飞控任务的内部 RAM 分配。

## 11. 测试/验收

1. USB 烧录 AB 分区，`ota_0` 启动正常，`stabilizerTest=1`、`Ready to fly`。
2. 长按 SW1 进入 OTA 模式，STA 连接 LAN，浏览器可打开页面。
3. 上传新固件 → 写 `ota_1` → 重启 → 正常飞行固件，`active_flight_slot=1`。
4. 再 OTA → 写 `ota_0`；A/B 交替正确。
5. 上传损坏镜像 → `esp_ota_end` 拒绝，当前固件不变。
6. 上传首次启动即崩溃的镜像（测试用）→ bootloader 自动回滚旧槽。
7. OTA 中断电 → 当前槽仍可启动，重新 OTA。
8. STA 失败 → SoftAP 回退；配置后 STA 成功。
9. 错误密码 → 401，不写 Flash。
10. 低电压 → 警告/拒绝；USB-only 强制更新可用。
11. 长按 SW1 在油门非 0 或电机未停转时被忽略。
12. 无 factory 的 USB 救砖流程验证。
13. STA 连接后中途断开：SoftAP 仍可访问，HTTP 页面可重试，不重启。

## 12. 风险与待确认

1. **内存**：这是 AB-only 的最大风险；先做编译验证。Go/No-Go 标准见第 10 节；不达标时先精简/PSRAM，仍不达标则停下来向你确认是否接受 factory C 或裁剪飞行功能。
2. **无 factory 恢复**：飞行固件损坏只能 USB；用户已接受 AB-only，但需确认量产可接受。
3. **OTA 入口互锁**：当前 `systemIsArmed()` 没有可靠解锁来源，OTA 用“油门 0 + 电机停转”互锁；正式飞行解锁逻辑是独立的安全问题，建议后续单独修复。
4. **STA 配网**：首次 OTA 模式需要 SoftAP 配置门户；用户已选择 STA/LAN，但需确认配网体验。
5. **APSTA 内存**：OTA 模式默认 APSTA 以提高可恢复性；若内存不足，降级为 STA 成功时关闭 AP、掉线时再开 AP。
6. **正常飞行 SoftAP**：保持现有行为；STA 只在 OTA 模式。
7. **长按 SW1 入口**：需要飞行固件正常运行；如果固件崩溃，无法进入 OTA（USB 恢复）。
8. **安全启动/签名 OTA**：暂不做。
9. **当前 bench `forceArm=true`**：临时补丁不进入 OTA 分支；正式飞行前必须处理解锁逻辑。

## 13. 实施顺序

1. 内存可行性编译（只加 OTA 组件/HTTP 链接，不改飞行行为）。
2. AB 分区表 + 4 MB 配置 + USB 首次烧录脚本。
3. `ota_mode` 组件：OTA 标志、SW1 长按、STA/SoftAP、HTTP 页面。
4. 飞行固件：main 分支、mark valid、active slot、PROJECT_VER。
5. A/B 升级、回滚、断电、STA 失败、USB 救砖测试。
6. 文档、脚本、验收记录。
