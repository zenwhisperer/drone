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
  │            └─ 上传/配置完成 → 清标志 → 重启
  │
  └─ 否 → 正常飞行
           ├─ Wi-Fi APSTA：3 路 STA 自动连接 + SoftAP
           ├─ 飞控任务/传感器/电机
           └─ 不启动 HTTP 后台
```

### 5.1 进入 Service 模式

- **长按 SW1（GPIO1）3 秒**，且：
  - `systemIsArmed() == false`；
  - 目标油门 `control.thrust == 0` 持续 2 秒；
  - 四个电机实际输出为 0；
  - 无急停/传感器故障。
- 满足后写 NVS `ota_mode=1`，`esp_restart()`。
- `app_main` 读取并立即清除标志；一次性，断电不会卡在 Service 模式。
- 可选：GPIO13 上电低电平检测直接进入 Service 模式（仅在飞行固件正常启动时有效）。

### 5.2 退出 Service 模式

- 上传成功/保存配置后：清标志，`esp_ota_set_boot_partition(update_slot)`（OTA 时），重启。
- 页面“重启回飞行”：清标志，重启。
- 断电：标志已消费，下一次启动回飞行固件；未完成的 OTA 槽不影响当前槽。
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

- 启动 APSTA：SoftAP `ESP-DRONE-OTA-XXXX`（密码 `12345678`）+ STA 自动连接。
- STA 掉线：SoftAP 保持可用，HTTP 页面 `192.168.4.1` 仍可访问；后台自动重连。
- 无配置/失败：通过 SoftAP `/wifi` 页面配置 3 路 STA。
- STA 成功：串口打印 IP；mDNS `esp-drone-ota.local`（可选）。

## 8. Web 后台（Service 模式）

### 8.1 运行位置

- 仅在 Service 模式运行；正常飞行模式不启动 HTTP 服务器。
- Service 模式不初始化飞控任务，HTTP/Wi-Fi 可用堆更宽裕。
- Web 资源以 C 数组嵌入固件（HTML/CSS/JS），不依赖 SPIFFS；`storage` 预留。

### 8.2 页面/接口

- `GET /`：单页仪表盘
  - 固件版本、运行槽、`ota_0/ota_1` 状态；
  - 电池电压、Wi-Fi STA 状态/IP、堆内存；
  - Wi-Fi 3 路配置；
  - PID/trim/飞行模式配置；
  - OTA 上传；
  - “重启回飞行”。
- `GET /api/status`：JSON 状态。
- `GET/POST /api/wifi`：读取/保存 3 路 Wi-Fi（优先级、启用、SSID/密码）。密码写入后不回显。
- `GET/POST /api/config`：精选配置。
- `POST /api/ota`：原始二进制上传（`application/octet-stream`），写非活动槽。
- `POST /api/reboot`：清标志并重启。
- `POST /api/boot`：手动选择 `ota_0/ota_1`（恢复用）。
- Basic Auth：`admin` / 默认 `espdrone`，首次启动串口打印；`/api/wifi` 可修改密码。所有接口需要认证。
- 上传/保存时显示进度；OTA 写入期间喂 WDT。

### 8.3 精选配置范围

**可写：**

- 3 路 Wi-Fi（SSID/密码/优先级/启用）。
- PID：
  - 姿态环 roll/pitch/yaw 的 kp/ki/kd；
  - 速率环 roll/pitch/yaw 的 kp/ki/kd。
- Trim：roll/pitch 角度补偿。
- 飞行模式：最大 roll/pitch 角度、最大 yaw 速率、最大/最小推力、X/Plus 模式（如果固件侧可运行时应用）。
- Web/OTA 管理密码。

**只读：**

- 固件版本、运行槽、芯片/Flash、堆内存、电池电压、Wi-Fi 状态。
- 完整 CRTP 参数 TOC 不通过 Web 暴露；如需高级调试继续用 cfclient。

**持久化：**

- 写入 `wifi_cfg` NVS；飞行固件启动时加载并应用到 PID/trim/飞行模式。
- 不在 Service 模式初始化完整飞控；只读写配置存储。

## 9. A/B OTA

- 正常/Service 模式都能识别当前槽（`active_flight_slot`）。
- Service 模式上传目标：当前槽之外的另一个槽；缺失时用 `esp_ota_get_next_update_partition(NULL)` 兜底。
- 上传镜像检查：
  - 首字节 `0xE9`；
  - `esp_app_desc_t.project_name == "ESPDrone"`；
  - `version` 包含 `ota`（`PROJECT_VER` 如 `1.1.0-ota`）。
- `esp_ota_end` 后 `esp_ota_set_boot_partition(update_slot)`；清 `ota_mode`；重启。
- 新固件启动后：
  - 自检成功 → `esp_ota_mark_app_valid_cancel_rollback()` + 写 `active_flight_slot`；
  - 关键传感器失败 → `esp_ota_mark_app_invalid_rollback_and_reboot()`；
  - 崩溃/未 mark valid → bootloader 回滚旧槽。
- 两个槽都无效 → USB 救砖。

## 10. 正常模式与 Service 模式对比

| 项目 | 正常飞行模式 | Service 模式 |
|---|---|---|
| 飞控任务 | 运行 | 不运行 |
| 电机/传感器 | 初始化 | 不初始化 |
| Wi-Fi | APSTA + 3 路 STA 自动连接 | APSTA + 3 路 STA |
| HTTP 后台 | 不启动 | 启动 |
| LED D9 | STA 连接中/已连接 | 同左 + 上传快闪 |
| OTA 上传 | 不支持（需进 Service） | 支持 |
| 参数配置 | 不支持（需进 Service） | 支持 |
| 退出 | 长按 SW1 进 Service | 重启回飞行 |

## 11. 内存可行性（Go/No-Go）

- 正常模式新增 APSTA + 3 路 STA 管理 + LED 状态；HTTP 不启动。
- Service 模式新增 HTTP 后台 + Web 资源 + APSTA；不启动飞控任务。
- 当前 free heap ~48 KB；正常模式 APSTA 可能吃掉一部分 Wi-Fi 缓冲。
- 第一步只编译不烧录，检查：
  - `idf.py size` 静态 DIRAM 不能为负，建议 ≥ 2 KB 余量；
  - 正常模式启动后 free heap ≥ 20 KB；
  - Service 模式 free heap ≥ 20 KB。
- 不达标顺序：
  1. 精简 Web 资源/端点、去掉 mDNS、减少 HTTP socket/栈；
  2. 正常模式 STA 连接成功时关闭 AP？不可，APP 需要 AP；或只在未解锁时开 STA，armed 时关闭 STA（会牺牲 LAN 状态）；
  3. 用 PSRAM 放 OTA/Web 缓冲（不用于飞控任务，验证时序）；
  4. 停下来汇报，确认是否裁剪功能或回到 factory 方案。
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

## 13. 风险/待确认

1. **内存**：APSTA + Web/OTA 是最大风险；先做编译/起步内存验证。不达标按第 11 节顺序处理，不静默降级。
2. **无 factory**：固件损坏只能 USB；用户已接受 AB-only。
3. **正式解锁行为变化**：油门解锁会改变现有 bench/APP 行为；需要台架和首飞验证。
4. **Web 配置持久化**：PID/trim/飞行模式需在飞行固件启动时应用；Service 模式不初始化飞控，需设计配置加载顺序。
5. **3 路 Wi-Fi 自动切换**：扫描/重连策略、APSTA 稳定性、对飞控时序的影响需要实测。
6. **D9 灯效**：正常模式不再显示 UDP 流量；如需要另行设计。
7. **安全**：Basic Auth 默认密码；量产可写出厂唯一密码；签名 OTA 后续。

## 14. 实施顺序

1. **只编译内存可行性**：加入 OTA/HTTP/Wi-Fi APSTA 骨架，测静态 DIRAM/堆；Go/No-Go。
2. AB 分区 + 4 MB 配置 + USB 首次烧录脚本。
3. 正式解锁状态机（移除 `forceArm`），台架验证。
4. Wi-Fi manager：3 路配置、自动连接/切换、D9 灯效。
5. Service 模式：SW1 入口、APSTA、HTTP 骨架、重启回飞行。
6. Web 后台：状态、Wi-Fi、PID/trim/飞行模式、OTA。
7. A/B 升级/回滚/断电/USB 救砖测试。
8. 文档、脚本、验收记录。
