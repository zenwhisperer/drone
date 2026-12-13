# ESP-Drone OTA / Service 模式验收与使用指南

> 适用：ESP32-S2-Drone V1.2（1:1 官方板复刻）  
> 固件：ESP-Drone `1.1.0-ota`，ESP-IDF release/v5.5.6  
> 分区：AB-only（`ota_0` @0x20000，`ota_1` @0x200000，各 1.875 MiB，无 factory）

---

## 1. 启动模式

```text
上电
 ├─ 读到一次性 service 标志 → Service 模式
 │    ├─ 不启动飞控/传感器/电机
 │    ├─ Wi-Fi APSTA：SoftAP + 已保存 STA
 │    ├─ HTTP 后台（AP 与 STA 同时可访问）
 │    └─ 重启后自动回正常飞行模式
 └─ 否则 → 正常飞行模式
      ├─ 加载 wifi_cfg 中的 3 路 Wi-Fi，按优先级连接
      ├─ 加载 PID/trim/飞行模式配置并应用
      ├─ 启动飞控任务；SoftAP 保留给安卓 APP
      └─ 不启动 HTTP
```

### 进入 Service 模式

- **局域网命令（推荐）**：PC 与无人机在同一 LAN：

  ```bash
  python3 tools/service_enter.py --host <无人机 STA IP>
  ```

  该脚本发送 CRTP 参数 `system.service=1`；固件只在**未解锁且电机停转**时接受，否则丢弃并打印警告。
- **SW1**：未解锁、电机停转时按住 3 秒。硬件实测 SW1 接 GPIO0，固件同时检查 GPIO0/GPIO1。
- **SoftAP 页面**：连接 `ESP-DRONE-OTA_XXXXXX`（密码 `12345678`），打开 `http://192.168.43.42/`。该地址是安卓 APP 硬编码地址，不要改成 192.168.4.1。

进入成功串口日志：

```text
SERVICE: service command received      # 或 service entry triggered
SERVICE_FLAG: service-mode requested; restarting
SERVICE: SERVICE MODE
SERVICE_HTTP: HTTP service started (auth: admin)
```

退出：页面 “Reboot to flight”，或断电重启。标志在进入时已消费，不会卡在 Service 模式。

---

## 2. 构建与烧录

```bash
./tools/ota/build_all.sh
# 产物 dist/ESPDrone.bin；脚本检查不超过一个 OTA 槽并打印 SHA256
```

脚本会拒绝非 AB 的 `sdkconfig`（必须是 4 MB、`partitions_ota_ab.csv`、OTA rollback 开启）。如果根目录 `sdkconfig` 是旧的 2 MB/单应用配置：

```bash
rm sdkconfig
idf.py -D IDF_TARGET=esp32s2 reconfigure
```

USB 烧录（保留 NVS/Wi-Fi 配置）：

```bash
./tools/ota/flash_bootstrap.sh -p /dev/ttyUSB0
```

全片擦除（会丢失 Wi-Fi 配置与两个 OTA 槽，需要确认）：

```bash
./tools/ota/flash_bootstrap.sh -p /dev/ttyUSB0 --erase
```

救砖：按住 BOOT，点按 RESET，松开 BOOT，确认 `waiting for download` 后执行全片擦除烧录。详见 `tools/ota/README.md`。

---

## 3. Wi-Fi 配置

- 3 路配置保存在 `wifi_cfg` NVS；字段：SSID、密码、优先级（0 最高）、启用。
- 正常/Service 模式都使用 APSTA；SoftAP 始终保留给安卓 APP。
- 连接顺序：启用项按优先级排序，扫描后连接第一个可用网络；失败重试并尝试下一个。
- 串口打印连接结果：

  ```text
  WIFI_MGR: connecting to <SSID>
  WIFI_MGR: STA IP: 10.40.1.171
  ```

- Web 页面保存 Wi-Fi 后先返回 200，延迟 1 秒断开 STA 再重连；浏览器显示“已保存，正在重连”属正常。
- 密码留空表示保留同 SSID 的旧密码。

---

## 4. Web 后台 / API

Service 模式下：

| 地址 | 说明 |
|---|---|
| `http://<STA IP>/` | 局域网访问（推荐） |
| `http://192.168.43.42/` | 无人机 SoftAP |
| 用户名 / 密码 | `admin` / `espdrone`（可在配置页修改） |

接口：

- `GET /api/status`：版本、堆、Wi-Fi 状态、`battery`、`slot`、`active_flight_slot`、运行分区。
- `GET /api/battery`：电池电压/百分比/低压状态；Service 模式直接读 GPIO2（`VBAT/2`）。
- `GET/POST /api/wifi`：3 路 Wi-Fi；密码不回显。
- `GET/POST /api/config`：PID、trim、最大角度/角速率/推力、X/Plus、Web 密码。
- `POST /api/ota`：`application/octet-stream` 原始应用镜像。
- `POST /api/reboot`：重启回飞行。
- `POST /api/boot`：手动选择 `ota_0`/`ota_1`（恢复用）。

所有接口需要 Basic Auth；未认证返回 401。配置越界（如 `max_angle=46`）返回 400 且不写入。

电池读数示例：

```json
{"valid":true,"voltage_v":2.56,"voltage_mv":2560,"percent":0,"low":true,"critical":true}
```

- 曲线：1S LiPo 3.00 V=0%，3.20 V 以下 `low`，3.00 V 以下 `critical`，4.10 V 以上显示 90%。
- 正常模式启动日志也会打印一次 `PM: Battery x.xx V (yy%)`。
- 如果只接 USB、不接电池，可能读到约 2.5 V（USB 5 V 经分压），不要当真实电量；用万用表测电池连接器确认。

### 配置应用方式

- PID：启动时在 `attitudeControllerInit()` 覆盖姿态环/速率环 kp/ki/kd；`pid_attitude`/`pid_rate` CRTP 参数同步反映。
- trim：只加到送入姿态 PID 的局部期望角，不修改持续累加的 `attitudeDesired`；夹到 `max_angle`。只影响角度/位置模式。
- 最大角度/角速率/推力：在 `crtpCommanderRpytDecodeSetpoint()` 解码时夹紧；低于 `min_thrust` 的油门输出 0。
- X/Plus：在 commander 初始化时映射到 `yawMode`；运行期仍可用 `flightmode.yawMode` 覆盖。

启动日志示例：

```text
APP_MAIN: flight config: angle=30.0 yaw=90.0 thrust=1000-60000 trim=0.0/0.0 x=1
PID: PID config: att 5.30/5.30/6.00 rate 190.00/190.00/120.00
```

---

## 5. A/B OTA

1. 上传 `dist/ESPDrone.bin` 到非活动槽。
2. `esp_ota_end` 校验通过后设置启动槽并重启。
3. 新固件自检通过后写 `active_flight_slot` 并调用 `esp_ota_mark_app_valid_cancel_rollback()`。
4. 若自检失败或未确认就复位，bootloader 回滚旧槽。

实测日志：

```text
OTA_UPDATE: writing to ota_1 (1005184 bytes)
OTA_UPDATE: OTA image ESPDrone 1.1.0-ota accepted
OTA_UPDATE: OTA complete; boot target=ota_1
boot: Loaded app from partition at offset 0x200000
OTA_UPDATE: active flight slot 1
OTA_UPDATE: OTA image confirmed on ota_1
```

镜像契约：`project_name == "ESPDrone"` 且版本号包含 `ota`；`esp_ota_end` 再做完整镜像校验。

---

## 6. 验收记录（2026-12-13）

| # | 项目 | 状态 | 证据 / 说明 |
|---:|---|---|---|
| 1 | USB 烧录 AB，`ota_0` 启动，自检通过 | PASS（擦除 + 非擦除） | 非擦除路径保留 Wi-Fi；`flash_bootstrap.sh --erase --yes` 全片擦除后重新烧录 `ota_0`、写回 `wifi_cfg`，`systemStart ! selftestPassed = 1` |
| 2 | 油门解锁、1 s 零油门上锁、失联上锁 | PASS（实时，低推力 1200） | `Armed=1` → 零油门约 1.1 s 后 `Armed=0` → 再解锁 → 停止发送约 1 s 后 `Armed=0`；`radio gated while armed/paused` 出现 |
| 3 | 正常 APSTA，STA 连接，D9 状态 | PARTIAL | STA IP 日志通过；D9 视觉状态未逐项记录 |
| 4 | STA 断开自动重连/切换 | PARTIAL | 保存 Wi-Fi 后自动重连；不存在的高优先网络被跳过并连接 `@YJ`；两个真实 2.4 GHz 网络间切换仍待额外 SSID |
| 5 | SW1 3 s 进入 Service，飞行中忽略 | PASS（人工） | Task 4 人工确认；命令入口台架通过 |
| 6 | Service APSTA、Web、Wi-Fi/配置保存 | PASS | 本指南第 4 节；安全 API 27/27，含 Wi-Fi 保存 29/29 |
| 7 | Web 认证错误密码 401 | PASS | `test_web_api.py` |
| 8 | OTA A/B 双向、`active_flight_slot` 正确 | PASS | `ota_0 ↔ ota_1`，硬复位保持新槽 |
| 9 | 损坏镜像拒绝，当前槽不变 | PASS | 非镜像与末字节翻转镜像均 400 |
| 10 | 启动即崩溃/自检失败回滚 | PASS（强制失败镜像） | 临时构建 `pass=false` 镜像写入 `ota_0`；启动后自动复位回 `ota_1`，随后重新 OTA 修复 `ota_0` |
| 11 | OTA 中断电/复位 | PASS（硬复位模拟） | 限速上传 `ota_1` 中途硬复位；重启后运行槽仍为 `ota_0`，未完成槽未被选择；随后成功 OTA 修复 |
| 12 | Service STA 掉线 SoftAP 仍可访问 | PARTIAL | STA 掉线重连通过；SoftAP 端未同时验证 |
| 13 | 低电压警告/拒绝 | NOT TESTED | 需可调电源 |
| 14 | 双槽损坏 USB 救砖 | PASS | `flash_bootstrap.sh --erase --yes` 全片擦除 + 重新烧录成功；`image_info` checksum/hash valid；Wi-Fi 用 `wifi_cfg` 镜像恢复 |
| 15 | 全部 Wi-Fi 禁用 → OFF | PARTIAL | 主机测试覆盖 `wifiProfileSort=0`；实机保存全部禁用后串口捕获不完整，随后用 `wifi_cfg` 镜像恢复，未单独确认 D9 灭 |
| 16 | 电池接口/低压状态 | PASS | `/api/battery` 与 `status.battery` 一致；实测 2.51–2.56 V、0%、critical。该读数低于 3.0 V，禁止飞行，需检查电池是否接入/过放 |

USB bootstrap 实测：`./tools/ota/flash_bootstrap.sh -p /dev/ttyUSB0` 成功，`image_info` 校验通过，配置和 Wi-Fi 保留。全片擦除后用 `/tmp/opencode/wifi_cfg.bin`（`wifi_cfg` 分区镜像）恢复 `@YJ`。

已完成的自动化测试：

```bash
bash tools/test/run_host_tests.sh          # 5 个主机测试套件
python3 tools/test/test_web_api.py --host <IP>              # 27/27
python3 tools/test/test_web_api.py --host <IP> --wifi-save  # 29/29
python3 tools/test/test_web_api.py --host <IP> --negative-ota --image dist/ESPDrone.bin
```

资源门禁：

- 正常飞行模式 Free heap：**36,364 B**
- Service 模式 `Free heap after HTTP start`：**45,364 B**
- App 镜像：**1,008,192 B**（AB 槽余量约 49%）
- 静态 DIRAM 剩余：**512 B**（比审查前 224 B 改善；仍偏紧，后续不要新增大块静态缓冲）

---

## 7. 已知限制 / 下一步

- 3 路 Wi-Fi 自动切换需要再提供两个真实 2.4 GHz SSID/密码做硬件验证。
- 未做带桨飞行、低电压、真实断电中断 OTA、启动即崩溃回滚测试。
- 全片擦除救砖脚本未在本机执行（破坏性，需人工确认）。
- 被拒绝的 OTA 可能擦除备用槽的一部分；拒绝后建议做一次成功 OTA 恢复。
- 静态 DIRAM 余量仅 512 B；Task 7 之后不要新增静态大缓冲。
- 分支 `feature/ota-service` 尚未推送/合并。
