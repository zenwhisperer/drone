# ESP-Drone S2 独立 OTA 接收固件设计

> **已被 AB-only 方案取代。** 最终设计是不使用 factory 分区；请以 `2026-12-13-drone-service-design.md` 为准。本文保留作为方案 C 的历史设计记录。

- 日期：2026-12-13
- 硬件：ESP32-S2-Drone V1.2（ESP32-S2-WROVER，4 MB Flash，2 MB PSRAM）
- 代码基线：`espressif/esp-drone` master `9d5a4f8` + 本地 `dev`
- ESP-IDF：**release/v5.5.6**（factory 与飞行工程统一）
- 目标方案：方案 C（独立 OTA 接收固件 / factory 分区），OTA 接收固件使用 Wi-Fi STA 接入局域网

---

## 1. 目标

1. 把 OTA 接收功能从飞行固件中彻底分离，飞行固件不承担 HTTP/OTA 代码，保持现有飞控内存余量。
2. 通过一个独立的 `factory` OTA 固件，在需要时进入 OTA 模式：
   - 以 **Wi-Fi STA** 连接局域网，PC/手机在同一局域网通过浏览器上传飞行固件；
   - STA 连接失败时回退到 SoftAP，仍可本地 OTA；
   - 支持首次 Wi-Fi 配置（配置门户）。
3. 飞行固件放在 `ota_0` / `ota_1` 双槽，支持 A/B 交替升级和启动失败回滚。
4. OTA 过程中断电/刷坏镜像不能变砖：`factory` 永远保留，可重新进入。
5. 量产可维护：物理按键/测试点可在飞行固件损坏时强制进入 factory；USB 保留为最终救砖通道。

## 2. 非目标

1. **不实现 BLE OTA**。ESP32-S2 没有 Bluetooth/BLE 射频，芯片层面不支持。
2. **不让飞行固件在正常飞行时使用 STA 模式**。飞行时仍使用现有 SoftAP + APP 控制；STA 只用于 OTA 接收固件。若后续需要通过局域网控制/遥测，另立需求。
3. 不实现安全启动/Flash 加密/签名 OTA（可作为后续量产加固）。
4. 不改变现有飞控算法、PID、传感器驱动。

## 3. 约束

| 项目 | 现状/约束 |
|---|---|
| Flash | 模块 4 MB；当前固件按 2 MB、单 factory 1 MB 分区构建 |
| 飞行固件 | 约 888 KB；DIRAM 99.35%，free heap 约 48 KB |
| 无线 | ESP32-S2 仅 2.4 GHz Wi-Fi，无 BT/BLE |
| OTA 必要空间 | bootloader + 分区表 + otadata + factory + 两个 OTA 应用槽 |
| 进入 OTA | SW1 是 GPIO1（Boot strap），按住上电会进入 ROM 下载模式，不能直接作为 bootloader factory-reset 按键 |
| 首次迁移 | 必须一次 USB 全片擦除/烧录以写入新分区表；之后才能 Wi-Fi OTA |

## 4. 方案比较与选择

| 方案 | 说明 | 取舍 |
|---|---|---|
| A | 飞行固件内置 HTTP OTA | 最方便；但 OTA 代码常驻飞行固件，占用内存/Flash，飞行固件更复杂 |
| B | 复用 CRTP/UDP 做精简 OTA | 内存较小；需要自定义分片/重传协议和 PC 工具 |
| **C（选定）** | **独立 factory OTA 固件 + 双 OTA 飞行槽** | 飞行固件最干净、可恢复性最好；实现/部署稍复杂 |

选择 C 的原因：飞行固件已经接近 DIRAM 上限，把 Wi-Fi/HTTP/OTA 栈放进 factory 固件可以避免挤占飞控内存；factory 常驻也提供可靠的恢复入口。

---

## 5. 总体启动架构

```text
Bootloader
   │
   ├─ 普通启动：otadata → ota_0 或 ota_1（飞行固件）
   │
   └─ 按住 OTA 按键上电（GPIO13 低电平保持 2 s）
          │ bootloader factory reset
          ▼
       factory 分区（OTA 接收固件）
          │  Wi-Fi STA 连接局域网
          │  HTTP 上传页面
          ▼
       写入非活动 ota_x 槽 → 设置启动分区 → 重启
          │
          ▼
       Bootloader → 新 ota_x
          │ 飞行固件自检通过后 mark_app_valid
          │ 启动失败 → bootloader 回滚/回到 factory
```

### 5.1 进入 OTA 模式的两条路径

1. **硬件按键（主路径，推荐）**
   - 使用 **GPIO13**（摄像头 VSYNC，当前飞控固件未使用）作为 OTA 按键/测试点，按下接地。
   - 配置 ESP-IDF bootloader：
     - `CONFIG_BOOTLOADER_FACTORY_RESET=y`
     - `CONFIG_BOOTLOADER_NUM_PIN_FACTORY_RESET=13`
     - `CONFIG_BOOTLOADER_FACTORY_RESET_PIN_LOW=y`
     - `CONFIG_BOOTLOADER_HOLD_TIME_GPIO=2`
     - `CONFIG_BOOTLOADER_OTA_DATA_ERASE=y`
     - `CONFIG_BOOTLOADER_DATA_FACTORY_RESET="fr_scratch"`（只清一个 4 KB 空分区，**不清 `nvs`/`wifi_cfg`**）
   - 上电时按住按键 2 秒，bootloader 清除 OTA 选择并启动 `factory`，即使飞行固件已损坏也能进入。
   - 产线/复刻板需要在 GPIO13 引出按键、测试点或 pogo pad；GPIO13 不得被摄像头模块驱动。

2. **飞行固件运行时长按 SW1（备用路径）**
   - 飞行固件正常运行时可检测 GPIO1 长按 3 秒（长按不会触发 ROM 下载，只有复位时按住才会）。
   - **安全门控**：仅当 `systemIsArmed() == false` 且油门为 0 持续 1 秒以上时才允许触发；飞行中长按直接忽略。
   - 触发后调用 `esp_ota_set_boot_partition(factory)` + `esp_restart()`。
   - 注意：`esp_ota_set_boot_partition(factory)` 会清空整个 `otadata`，所以这条路径同样会丢失“上一次飞行槽”的启动记录；新镜像失败后回到 factory，而不是自动回到旧飞行槽。
   - 该路径不需要额外硬件，但飞行固件崩溃时不可用；因此硬件按键仍是主路径。

> 如果 GPIO13 在你的板子上不可引出，需要改选其他空闲 GPIO；这会改变 bootloader 配置和硬件接线。备用路径长按 SW1 不应作为飞行中的重启手段。

---

## 6. Flash 分区设计（4 MB）

共享分区表文件：`partitions_ota.csv`

```csv
# Name,     Type, SubType, Offset,   Size,     Flags
nvs,        data, nvs,     0x9000,   0x6000,
otadata,    data, ota,     0xf000,   0x2000,
phy_init,   data, phy,     0x11000,  0x1000,
wifi_cfg,   data, nvs,     0x12000,  0x6000,
fr_scratch, data, nvs,     0x18000,  0x1000,
factory,    app,  factory, 0x20000,  0x100000,
ota_0,      app,  ota_0,   0x120000, 0x160000,
ota_1,      app,  ota_1,   0x280000, 0x160000,
storage,    data, spiffs,  0x3e0000, 0x20000,
```

- `factory` 1 MB：OTA 接收固件。
- `ota_0` / `ota_1` 各 1.375 MB：飞行固件（当前 888 KB，余量充足）。
- `wifi_cfg` 独立 NVS：保存 STA SSID/密码、OTA Basic Auth 密码、`active_flight_slot`。
- `fr_scratch` 4 KB 空分区：bootloader factory reset 只清它，**保留 `nvs` 和 `wifi_cfg`**。飞行固件的配置块/校准值不因进入 OTA 而丢失。
- `otadata`：ESP-IDF OTA 启动选择。
- `storage`：预留 SPIFFS/日志/参数，当前不必须。

需要在 S2 构建中设置：

```text
CONFIG_ESPTOOLPY_FLASHSIZE_4MB=y
CONFIG_PARTITION_TABLE_CUSTOM=y
CONFIG_PARTITION_TABLE_CUSTOM_FILENAME="partitions_ota.csv"
CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y
CONFIG_BOOTLOADER_FACTORY_RESET=y
CONFIG_BOOTLOADER_NUM_PIN_FACTORY_RESET=13
CONFIG_BOOTLOADER_FACTORY_RESET_PIN_LOW=y
CONFIG_BOOTLOADER_HOLD_TIME_GPIO=2
CONFIG_BOOTLOADER_OTA_DATA_ERASE=y
CONFIG_BOOTLOADER_DATA_FACTORY_RESET="fr_scratch"
```

---

## 7. Factory OTA 接收固件

### 7.1 工程位置

新增独立 ESP-IDF 工程：

```text
ota_receiver/
  CMakeLists.txt
  main/
    CMakeLists.txt
    main.c
    wifi_sta.c
    ota_http.c
    config_portal.c
    board_power.c
```

不链接飞控 `components/`，只使用 ESP-IDF 组件：`nvs_flash`、`esp_wifi`、`esp_netif`、`esp_http_server`、`app_update`、`esp_timer`、`mdns`（可选）、`driver`。

### 7.2 Wi-Fi 行为

启动顺序：

1. 初始化 `wifi_cfg` NVS 分区，读取 STA SSID/密码。
2. 有配置：以 STA 模式连接局域网，最多等待 15 秒。
3. 连接成功：
   - 通过 DHCP 获得 IP；
   - 串口打印 IP；
   - 启动 mDNS `esp-drone-ota.local`（可选）；
   - 启动 HTTP OTA 服务器。
4. 无配置或 STA 失败：
   - 启动 SoftAP：`ESP-DRONE-OTA-XXXX`，密码 `12345678`；
   - 启动同一套 HTTP 服务（`192.168.4.1`）；
   - 提供 `/wifi` 配置页面，用户输入 LAN SSID/密码，保存到 `wifi_cfg` 后重试 STA。
5. 如果 STA 成功但之后断开，可回退到 SoftAP 配置模式，或保持 STA 重连。

### 7.3 HTTP 页面与接口

- `GET /`：状态页
  - factory 版本、芯片/Flash 信息；
  - 当前 `active_flight_slot`；
  - `ota_0` / `ota_1` 的有效性和版本；
  - 文件选择 + 上传按钮；
  - Wi-Fi 配置入口。
- `POST /update`：
  - 使用浏览器 JS 以 `application/octet-stream` 原始二进制 POST 固件（避免 multipart 解析）。
  - 服务器端：
    1. 校验 Basic Auth；
    2. 检查 `Content-Length` 不超过目标分区大小；
    3. `esp_ota_begin(update_partition, size, &handle)`；
    4. 循环 `httpd_req_recv()` + `esp_ota_write()`；
    5. `esp_ota_end()` 校验镜像；
    6. `esp_ota_set_boot_partition(update_partition)`；
    7. 返回成功页面，延时 2 秒 `esp_restart()`。
- `GET/POST /wifi`：配置 STA SSID/密码。
- `POST /boot`（可选）：手动选择启动 `ota_0`/`ota_1`，用于新固件失败后的恢复。
- `GET /status`：JSON 状态，便于脚本化。

### 7.4 目标 OTA 槽选择

- 飞行固件每次成功启动后把当前槽（0/1）写入 `wifi_cfg` 的 `active_flight_slot`。
- Factory 固件读取该值，更新**另一个**槽：
  - `active_flight_slot=0` → 更新 `ota_1`；
  - `active_flight_slot=1` → 更新 `ota_0`；
  - 缺失/损坏 → 使用 `esp_ota_get_next_update_partition(NULL)` 作为兜底，并记录警告。
- 更新完成后设置启动分区为新槽；新飞行固件自检通过后更新 `active_flight_slot`。

### 7.5 安全与电源

- HTTP Basic Auth：
  - 用户名固定 `admin`；
  - **首次启动使用固定默认密码 `espdrone`**，串口启动日志打印提示；用户通过 `/wifi` 页面修改；
  - 修改后的密码保存在 `wifi_cfg`；量产可在出厂时写入每机唯一密码并贴标签；
  - 所有 `/update`、`/boot`、`/wifi` 接口都要求认证。SoftAP 配置门户在首次配置时也使用该默认密码，不采用“无密码配置”以避免局域网内被随意改配。
- 镜像校验：
  - `esp_ota_end` 负责镜像完整性；
  - 额外检查首字节 `0xE9`（ESP 应用镜像 magic）和大小；
  - **OTA 契约检查**：读取上传镜像的 `esp_app_desc_t`，要求 `project_name == "ESPDrone"` 且 `version` 包含 `ota` 标记（飞行固件用 `PROJECT_VER="1.1.0-ota"` 这类版本号）。没有 OTA 契约的旧固件直接拒绝，避免刷入不会 `mark_app_valid`/写 `active_flight_slot` 的镜像。
- 电源检查：
  - 通过 GPIO2 ADC 读取电池电压（分压 ×2）；
  - 低于约 3.5 V 时在页面警告并拒绝 OTA；
  - 页面提供“强制更新”勾选项，供仅 USB 供电、没有电池的台架场景使用；
  - OTA 期间保持 USB 或充足电池供电。
- OTA 模式不初始化电机、传感器、飞控任务；只运行 Wi-Fi/HTTP/OTA。
- 看门狗：HTTP OTA 写入 Flash 时定期 `esp_task_wdt_reset()`，避免长写触发 WDT。

### 7.6 状态指示

- 复用 D7/D8/D9（GPIO7/8/9）：
  - OTA 模式：慢闪；
  - STA 已连接：常亮/双闪；
  - 上传中：快闪；
  - 失败：错误闪烁。
- 串口 115200 打印 STA IP、上传进度、错误信息。

---

## 8. 飞行固件改动

1. **构建配置**
   - 使用 `partitions_ota.csv`、4 MB Flash、`CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y`。
   - 关闭/回退当前的 bench `forceArm=true` 临时补丁；OTA 功能在独立分支开发。

2. **启动有效性标记**
   - 在 `systemTask` 完成自检、`systemStart()` 成功后调用：
     ```c
     esp_ota_mark_app_valid_cancel_rollback();
     ```
   - 将当前运行槽（`ota_0`/`ota_1`）写入 `wifi_cfg` 的 `active_flight_slot`。
   - 设置 `PROJECT_VER` 包含 `ota` 标记（例如 `1.1.0-ota`），供 factory 固件识别 OTA 契约。
   - 如果新固件启动失败/崩溃，bootloader 按 otadata 回滚或进入 factory；factory 页面可手动启动另一个有效槽。

3. **进入 OTA 模式**
   - 主路径：GPIO13 按键由 bootloader 处理，飞行固件无需代码。
   - 备用：飞行固件检测 SW1/GPIO1 长按 3 秒；**仅在未解锁且油门为 0 持续 1 秒以上时允许**，否则忽略。
   - 触发后调用 `esp_ota_set_boot_partition(factory)` + `esp_restart()`。
   - 该功能放在低优先级小任务或 `systemTask` 轮询，不进入稳定器高频路径。

4. **不引入 HTTP/OTA 代码到飞行固件**，只使用 `app_update` 的少量 API。

---

## 9. 更新流程

### 9.1 首次部署（USB）

1. 构建 factory OTA 固件和飞行固件。
2. USB 全片擦除并烧录：
   - bootloader；
   - `partitions_ota.csv`；
   - factory 固件到 `0x20000`。
3. 上电启动 factory（otadata 为空时 bootloader 选择 factory）。
4. 配置 Wi-Fi STA（或使用 SoftAP 回退）。
5. 浏览器上传飞行固件 → 写入 `ota_0` → 设置启动 → 重启。
6. 飞行固件启动、自检、`mark_app_valid`、写入 `active_flight_slot=0`。

### 9.2 正常 OTA

1. 按住 GPIO13 OTA 按键上电 2 秒（或飞行固件长按 SW1）。
2. factory 启动，STA 连接局域网，串口打印 IP。
3. PC/手机同局域网打开 `http://<ip>/`。
4. 上传新的 `ESPDrone.bin`。
5. factory 写入非活动槽（0→1 或 1→0），设置启动分区，重启。
6. 新飞行固件启动并 `mark_app_valid`；失败则回滚/回到 factory。

### 9.3 恢复

- 飞行固件损坏：按住 GPIO13 上电 → factory；重新 OTA。
- factory 损坏：USB 重新烧录 factory/bootloader/分区表。
- 两个 OTA 槽都无效：bootloader 选择 factory；重新 OTA。
- OTA 中断电：非活动槽写入不完整，factory 仍在；重新上传。
- 新飞行镜像启动失败：**GPIO13 和 SW1 两条进入 factory 的路径都会清空 `otadata`**（`esp_ota_set_boot_partition(factory)` 的语义），因此新镜像失败后通常直接回到 factory，而不是自动回到旧飞行槽；factory 状态页列出 `ota_0`/`ota_1` 的有效性，并提供“启动此槽”按钮，用户可手动恢复旧固件。
- 若要“自动回滚到旧飞行槽”，两条路径都不够：需要自定义 bootloader/保留 otadata 的进入机制，或改变架构（例如飞行固件内置 OTA），见待确认项。

### 9.4 回滚语义

- 本设计优先保证 **factory 永远可恢复**；旧飞行槽的数据不会被擦除（只更新非活动槽）。
- GPIO13 和 SW1 两条进入 factory 的路径都会清 `otadata`；因此新镜像失败时通常进入 factory，而不是自动切回旧飞行槽。
- 如果用户要求“新镜像启动失败自动回到旧飞行固件”，需要：
  1. 自定义 bootloader：在 GPIO 触发时直接启动 factory，但**不修改 otadata**；或
  2. 改变 factory/otadata 管理方式，由 factory 在设置新槽前保存旧槽记录并在失败时恢复；
  3. 或放弃方案 C，改为飞行固件内置 OTA（方案 A）。
- 该选择会显著影响实现复杂度，需你确认。

---

## 10. 工程与脚本

新增：

```text
partitions_ota.csv
ota_receiver/                 # factory OTA 工程
tools/ota/build_all.sh        # 构建 factory + flight
tools/ota/flash_bootstrap.sh  # USB 全片擦除 + bootloader/分区/factory
tools/ota/README.md           # 使用说明
```

飞行工程保持根目录，新增 `sdkconfig.defaults.ota` 或在 `sdkconfig.defaults.esp32s2` 中加入 OTA 配置。两个工程必须使用同一份分区表和一致的 bootloader 配置。

---

## 11. 测试/验收

1. USB 烧录 factory + 分区表，设备启动 factory；STA 配置成功并获得 IP。
2. 上传飞行固件，写入 `ota_0`，重启后飞行固件 `stabilizerTest=1`、`Ready to fly`。
3. 再次进入 OTA，上传新固件写入 `ota_1`，重启正常；`active_flight_slot` 正确切换。
4. 上传损坏镜像：`esp_ota_end` 拒绝，当前飞行固件不受影响。
5. 上传会导致启动崩溃的镜像（测试用）：bootloader 回滚/进入 factory，可恢复。
6. OTA 过程中断电：重新上电进入 factory，可重试。
7. STA 失败：自动回退 SoftAP，仍可配置/上传。
8. 错误密码：`/update` 返回 401，不写 Flash。
9. 低电压：页面警告/拒绝 OTA。
10. GPIO13 按住上电可强制进入 factory（飞行固件正常/损坏两种状态）。

---

## 12. 设计决策与待确认

### 12.1 Builder-check 后已决定

- **ESP-IDF 版本**：以 **release/v5.5.6** 为准；factory 工程和飞行工程共用同一 bootloader/分区表/工具链。
- **NVS 保留**：factory 进入时只清 `fr_scratch`，不清 `nvs`/`wifi_cfg`；飞行固件校准和 OTA 配网信息都保留。
- **SW1 长按安全**：仅未解锁且油门为 0 持续 1 秒以上时允许；飞行中忽略。
- **首次认证**：默认 `admin` / `espdrone`，串口打印提示；可通过 `/wifi` 修改。量产可写每机唯一密码并贴标签。
- **旧镜像**：factory 只接受带 `ota` 版本标记的 `ESPDrone` 镜像；没有 OTA 契约的旧固件拒绝。
- **USB-only**：电压低于 3.5 V 默认拒绝，页面提供“强制更新”供无电池台架使用。
- **STA 范围**：只有 factory OTA 固件使用 STA；飞行固件保持 SoftAP。
- **factory 大小**：1 MB 是设计目标；实际编译若超过，调整为 factory 0.875–0.9375 MB、飞行槽约 1.4 MB。

### 12.2 需要你确认

1. **GPIO13 是否可引出**：bootloader 在 ESP32-S2 上支持 GPIO 0–46 作为 factory-reset 引脚，GPIO13 本身完全可用；问题只剩你的板子上是否有可引出的焊盘/测试点/按键，以及该网络是否会被摄像头模块驱动。如果不可用，需要改选其他空闲 GPIO，或退回“长按 SW1 + USB 救砖”。
2. **失败回滚语义**：新飞行镜像启动失败后，你能接受“回到 factory，手动选择旧槽”吗？还是必须“自动回到旧飞行固件”？
   - 当前设计：GPIO13 和 SW1 两条进入 factory 的路径都会清空 `otadata`，所以失败后回到 factory，页面手动启动旧槽。
   - 自动回滚：需要自定义 bootloader（GPIO 触发时启动 factory 但不改 otadata）或改变架构，工作量明显增加。
3. **旧固件兼容**：是否还需要刷入没有新 OTA 契约的旧 `ESPDrone.bin`？默认不支持。
4. **量产认证**：默认固定密码是否够用？还是需要出厂每机唯一密码/标签？

---

## 13. 实施顺序（高层）

1. 分区表 + 4 MB 配置 + 首次 USB 烧录脚本。
2. factory 最小工程：Wi-Fi STA + HTTP + OTA + NVS 配网。
3. 飞行固件：rollback 标记 + active slot + OTA 入口（长按 SW1）。
4. Bootloader GPIO13 factory-reset 配置与按键验证。
5. 双槽 A/B 升级、回滚、断电测试。
6. 文档、脚本、验收记录。
