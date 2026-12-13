# OTA / 救砖工具

## 构建

```bash
./tools/ota/build_all.sh
```

产物：`dist/ESPDrone.bin`（仅应用镜像，约 1.0 MB），同时打印 SHA256。脚本会检查镜像不超过一个 OTA 槽（0x1e0000），并拒绝使用非 AB 的 `sdkconfig`（必须是 4 MB、`partitions_ota_ab.csv`、OTA rollback 开启）。

如果 `sdkconfig` 是旧的 2 MB/单应用配置：

```bash
rm sdkconfig
idf.py -D IDF_TARGET=esp32s2 reconfigure
```

等价手动命令：

```bash
source ~/esp/idf-env.sh
idf.py -B build-ota -D IDF_TARGET=esp32s2 build
```

## USB 烧录 / 救砖

保留 `wifi_cfg` 和 NVS，只重写 bootloader、分区表、otadata 和 `ota_0`：

```bash
./tools/ota/flash_bootstrap.sh -p /dev/ttyUSB0
```

全片擦除（会丢失 Wi-Fi 配置、两个 OTA 槽；需输入 `ERASE` 确认）：

```bash
./tools/ota/flash_bootstrap.sh -p /dev/ttyUSB0 --erase
```

自动化环境可加 `--yes`。Windows 下把端口换成 `COMx`，并在 ESP-IDF 终端中运行。

### 完全变砖时

1. 按住 BOOT（GPIO0）不放，点按 RESET，再松开 BOOT；
2. 确认串口出现 `waiting for download`；
3. 执行：

```bash
./tools/ota/flash_bootstrap.sh -p /dev/ttyUSB0 --erase --yes
```

本机 WSL 的串口通常是 `/dev/ttyUSB0`。若 `esptool` 报权限错误，把用户加入 `dialout` 组或临时用 `sudo`。

## 局域网 OTA

1. 无人机正常飞行模式会以 STA 连接已保存的 2.4 GHz Wi-Fi，串口打印：

   ```
   WIFI_MGR: STA IP: 10.40.1.171
   ```

2. 进入 Service 模式（任选其一）：
   - PC 在局域网内：

     ```bash
     python3 tools/service_enter.py --host 10.40.1.171
     ```

   - 或长按 SW1 3 秒（未解锁、电机停转）；
   - 或连无人机 SoftAP 后打开 `http://192.168.43.42/`。

3. 浏览器打开 `http://10.40.1.171/`（或 SoftAP 地址），登录 `admin / espdrone`。
4. 在 “Firmware OTA” 中选择 `dist/ESPDrone.bin` 上传；成功后自动重启并进入新槽。
5. 串口应出现：

   ```
   OTA_UPDATE: OTA complete; boot target=ota_1
   OTA_UPDATE: active flight slot 1
   OTA_UPDATE: OTA image confirmed on ota_1
   ```

## 注意

- 只上传**应用镜像** `ESPDrone.bin`，不要上传 merged flash 镜像或 bootloader。
- OTA 镜像必须满足：`project_name == "ESPDrone"` 且版本号包含 `ota`（当前 `1.1.0-ota`）。
- OTA 写入非活动槽；掉电中断不会破坏当前运行槽，重新进入 Service 重试即可。
- 被拒绝的上传可能已经擦掉备用槽的一部分；拒绝后建议再做一次成功 OTA 恢复备用槽。
- Service 模式页面和 API 只在 Service 模式运行；正常飞行模式不启动 HTTP。
- 默认 Web 密码为 `espdrone`，首次使用后建议在配置页修改并重新登录。
- 更完整的验收记录见 `docs/zh_CN/ota_service_guide.md`。
