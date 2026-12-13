# ESP-Drone ESP32-S2 电机与姿态控制说明

> 适用硬件：ESP32-S2-Drone V1.2（ESP32-S2-WROVER + MPU6050）  
> 代码基线：`espressif/esp-drone` master，commit `9d5a4f8`  
> 固件环境：ESP-IDF v5.5.6，目标 `esp32s2`

---

## 1. 总体架构

ESP-Drone 的飞控核心来自 Crazyflie，采用“传感器 → 状态估计 → 串级 PID → 混控 → PWM”的控制链路：

```text
APP / 游戏手柄
      │ Wi-Fi UDP + CRTP
      ▼
crtp_commander_rpyt
  解析 roll / pitch / yaw / thrust，生成 setpoint
      │
      ▼
controllerPid（500 Hz）
  外环：角度 PID  → 期望角速率
  内环：角速率 PID → roll / pitch / yaw 修正量
      │  control_t { roll, pitch, yaw, thrust }
      ▼
powerDistribution（1 kHz）
  X 型四旋翼混控，分配为 M1–M4 推力
      │
      ▼
motorsSetRatio()
  16 位推力指令 → 8 位 LEDC 占空比
      │
      ▼
LEDC 15 kHz PWM → 四个有刷电机 MOSFET
```

主循环是 `stabilizerTask`，运行频率 **1 kHz**，任务优先级 7：

- 函数入口：`components/core/crazyflie/modules/src/stabilizer.c:242`
- 主要调用顺序：`stabilizer.c:301-321`

---

## 2. 任务时序

| 环节 | 频率 | 代码位置 |
|---|---:|---|
| 主稳定循环 | 1000 Hz | `stabilizer_types.h:270` |
| 姿态/速率控制 | 500 Hz | `stabilizer_types.h:271` |
| 位置控制 | 100 Hz | `stabilizer_types.h:272` |
| 互补滤波姿态更新 | 250 Hz | `estimator_complementary.c:40` |
| MPU6050 采样 | 1000 Hz | `sensors_mpu6050_hm5883L_ms5611.c:451-460` |
| 电机 PWM | 15 kHz | `motors.c:112-117` |

`STABILIZER_TASK_PRI` 在 `components/config/include/config.h` 中定义为 7；S2 是单核，实际调度依赖 FreeRTOS 优先级。

主循环中的关键顺序：

```c
// stabilizer.c:301-321（节选）
stateEstimator(&state, &sensorData, &control, tick);
commanderGetSetpoint(&setpoint, &state);
controller(&control, &setpoint, &sensorData, &state, tick);

if (emergencyStop || (systemIsArmed() == false)) {
    powerStop();
} else {
    powerDistribution(&control);
}
```

---

## 3. 姿态估计

### 3.1 MPU6050 采集

S2 主板上只有 MPU6050，接在 I2C0：

| 信号 | GPIO |
|---|---|
| I2C0_SDA | GPIO11 |
| I2C0_SCL | GPIO10 |
| MPU6050 INT | GPIO12 |

MPU6050 配置（`sensors_mpu6050_hm5883L_ms5611.c:451-460`）：

- 采样率：**1 kHz**
- DLPF：**42 Hz**（S2 板振动较大，使用较低带宽）
- 陀螺仪/加速度计分别经过二阶低通滤波器

采集流程：

```text
MPU6050 INT (GPIO12)
      │ GPIO 中断
      ▼
sensorsDataReady 信号量
      │
      ▼
sensorsTask：I2C 读取 14 字节原始数据
      │  processAccGyroMeasurements()
      │  零偏/比例校准、低通滤波
      ▼
accelerometerDataQueue / gyroDataQueue
      │
      ▼
dataReady 信号量 → 解锁 stabilizerTask
```

对应代码：`sensors_mpu6050_hm5883L_ms5611.c:248-301`。

### 3.2 上电校准

- 陀螺零偏：收集 **1024 个样本**，计算方差和均值
- 方差低于阈值才认为校准成功
- `sensorsAreCalibrated()` 返回 `gyroBiasFound`
- 校准期间 `stabilizerTask` 会等待，不会进入飞行控制

因此上电后必须把飞机静止放平，直到校准完成。

### 3.3 默认互补滤波器

没有扩展板时，S2 默认使用 `complementaryEstimator`：

- `estimator.c`：`DEFAULT_ESTIMATOR = complementaryEstimator`
- 只有光流等扩展板注册 Kalman 需求时，才切换到 Kalman
- 入口：`estimator_complementary.c:70`

实际启用的滤波器是 **Mahony 四元数互补滤波**（`sensfusion6.c`，`MADWICK_QUATERNION_IMU` 未启用）：

- 陀螺仪积分得到姿态变化
- 加速度计测量重力方向，修正 roll/pitch 的积分漂移
- 更新频率 250 Hz
- 输出 `state.attitude.roll/pitch/yaw`，单位：度

```c
// estimator_complementary.c:73
if (RATE_DO_EXECUTE(ATTITUDE_UPDATE_RATE, tick)) {
    sensfusion6UpdateQ(sensorData->gyro.x, sensorData->gyro.y, sensorData->gyro.z,
                       sensorData->acc.x, sensorData->acc.y, sensorData->acc.z,
                       ATTITUDE_UPDATE_DT);

    sensfusion6GetEulerRPY(&state->attitude.roll,
                           &state->attitude.pitch,
                           &state->attitude.yaw);
}
```

> **注意：** S2 单主板没有磁力计，yaw 没有绝对参考，完全靠陀螺积分，会缓慢漂移。因此默认 yaw 使用速率模式控制，而不是绝对角度保持。

### 3.4 Kalman 估计器（可选）

- 代码：`estimator_kalman.c`
- 用于光流定点、TOF/气压定高等场景
- `setCommandermode(POSHOLD_MODE)` / `POSSET_MODE` 会 `registerRequiredEstimator(kalmanEstimator)`
- 没有扩展板的 S2 默认不会使用 Kalman

---

## 4. 姿态控制

### 4.1 控制器选择

默认控制器是 PID：

- `controller.c`：`DEFAULT_CONTROLLER = ControllerTypePID`
- 主函数：`controller_pid.c:62`

### 4.2 外环：角度 → 期望角速率

500 Hz 执行，输入目标角度和估计角度，输出期望角速率：

```c
// controller_pid.c:92
attitudeControllerCorrectAttitudePID(
    state->attitude.roll, state->attitude.pitch, state->attitude.yaw,
    attitudeDesired.roll, attitudeDesired.pitch, attitudeDesired.yaw,
    &rateDesired.roll, &rateDesired.pitch, &rateDesired.yaw);
```

- 目标角度：来自 APP/cfclient 的 `setpoint->attitude`
- 实际角度：来自姿态估计的 `state->attitude`
- 输出：`rateDesired`，单位 deg/s

S2 专用角度环参数（`components/core/crazyflie/modules/interface/pid.h`）：

| 轴 | Kp | Ki | Kd |
|---|---:|---:|---:|
| Roll | 5.3 | 2.5 | 0 |
| Pitch | 5.3 | 2.5 | 0 |
| Yaw | 6.0 | 1.0 | 0.35 |

### 4.3 内环：角速率 → 混控修正量

同样 500 Hz 执行：

```c
// controller_pid.c:109
attitudeControllerCorrectRatePID(
    sensors->gyro.x, -sensors->gyro.y, sensors->gyro.z,
    rateDesired.roll, rateDesired.pitch, rateDesired.yaw);

attitudeControllerGetActuatorOutput(&control->roll,
                                    &control->pitch,
                                    &control->yaw);
```

- 输入：期望角速率、MPU6050 实际角速率
- 输出：`control->roll/pitch/yaw`，最终送入混控
- 输出经过 `saturateSignedInt16()` 饱和到 int16 范围

S2 专用速率环参数：

| 轴 | Kp | Ki | Kd |
|---|---:|---:|---:|
| Roll | 190 | 440 | 2.6 |
| Pitch | 190 | 440 | 2.6 |
| Yaw | 120 | 16.7 | 0 |

代码中对 `gyro.y` 和 `control->yaw` 做了符号反转，这是为了匹配 Crazyflie 的机体坐标系。

### 4.4 Yaw 速率模式

默认飞行模式：

```c
// crtp_commander_rpyt.c:74-76
stabilizationModeRoll  = ANGLE;
stabilizationModePitch = ANGLE;
stabilizationModeYaw   = RATE;
```

Yaw 是速率模式，代码先把角速率指令积分成目标 yaw：

```c
// controller_pid.c:67
if (setpoint->mode.yaw == modeVelocity) {
    attitudeDesired.yaw += setpoint->attitudeRate.yaw * ATTITUDE_UPDATE_DT;
}
```

之后仍然走“外环 yaw 角度 PID → 内环 yaw 速率 PID”的串级结构。

### 4.5 推力来源

普通手动模式：

```c
// controller_pid.c:78
if (setpoint->mode.z == modeDisable) {
    actuatorThrust = setpoint->thrust;
}
```

如果启用了定高/定点，`positionController` 以 100 Hz 运行，输出 `actuatorThrust` 和姿态目标。S2 单主板没有气压计/光流，默认只能手动推力；定高/定点需要扩展板。

### 4.6 零推力保护

当 `control->thrust == 0` 时：

```c
// controller_pid.c:137-150
control->thrust = 0;
control->roll = 0;
control->pitch = 0;
control->yaw = 0;
attitudeControllerResetAllPID();
positionControllerResetAllPID();
```

同时重置所有 PID，避免积分饱和导致下一次起飞时突然抽动。

---

## 5. 电机控制

### 5.1 X 型混控

`power_distribution_stock.c:87` 把 `roll/pitch/yaw/thrust` 分配到四个电机。S2 默认 `QUAD_FORMATION_X`（`config.h:47`）：

```c
// power_distribution_stock.c:91-98
int16_t r = control->roll / 2.0f;
int16_t p = control->pitch / 2.0f;

motorPower.m1 = T - r + p + yaw;
motorPower.m2 = T - r - p - yaw;
motorPower.m3 = T + r - p + yaw;
motorPower.m4 = T + r + p - yaw;
```

含义：

- 总推力 `T` 平均分配给四个电机
- Roll 让左右两侧差动
- Pitch 让前后两侧差动
- Yaw 让对角电机差动，产生反扭矩

每个结果都会被 `limitUint16()` 限制到 `0..65535`；默认 `idleThrust = 0`。

### 5.2 电机驱动

`motors.c:234`：

```c
bool motorsSetRatio(uint32_t id, uint16_t ithrust)
{
    ...
    ratio = ithrust;
    ledc_set_duty(..., motorsConv16ToBits(ratio));
    ledc_update_duty(...);
}
```

- 输入：16 位归一化推力指令（0–65535）
- 输出：8 位 LEDC 占空比（0–255）
- PWM 频率：15 kHz
- LEDC 通道：4–7
- S2 默认引脚：
  - M1 = GPIO5
  - M2 = GPIO6
  - M3 = GPIO3
  - M4 = GPIO4

电机类型为 `BRUSHED`，直接驱动有刷电机 MOSFET，不是 ESC/DShot。

### 5.3 PWM 初始化

```c
// motors.c:112-117
ledc_timer_config_t ledc_timer = {
    .duty_resolution = MOTORS_PWM_BITS,  // 8 bit
    .freq_hz = 15000,
    .speed_mode = LEDC_LOW_SPEED_MODE,
    .timer_num = LEDC_TIMER_0,
    .clk_cfg = LEDC_AUTO_CLK,
};
```

`MOTORS_PWM_BITS` 在 `motors.h:39` 定义为 `LEDC_TIMER_8_BIT`。

### 5.4 安全保护

- `motorsInit()` 初始化时先把四个通道占空比清零
- 任何一次 `ledc_set_duty` / `ledc_update_duty` 失败，会调用 `motorsForceStopAll()` 并将 `isHealthy` 置为 false
- `stabilizerTask` 在未解锁或急停时调用 `powerStop()`，四个电机直接置 0
- `CONFIG_MOTORS_STARTUP_TEST` 默认关闭，上电不会自动转电机

---

## 6. 解锁与失效保护

### 6.1 解锁门槛

正式固件使用油门状态机，`forceArm` 旁路已删除：

```text
上电: armed = false
APP 先发 thrust == 0（解锁 thrustLocked）
之后 thrust > 0 → armed = true
thrust == 0 持续 1 秒 → armed = false
失联 > 500 ms / 急停 / 严重低电量 / 自检失败 → 强制 disarm
```

- 状态机在 `components/core/crazyflie/modules/src/arm_state.c`。
- 只在 stabilizer 任务里用**同一个毫秒时基**调用 `armStateOnThrottle()` / `armStateTick()`；CRTP 任务不再直接解锁。
- `systemSetArmed(true)` 被忽略；`systemSetArmed(false)` 强制上锁。
- 未解锁时 `stabilizerTask` 每轮调用 `powerStop()`。

### 6.2 油门锁定

`crtp_commander_rpyt.c:166-180`：

```c
if (values->thrust == 0) {
    thrustLocked = false;
}
if (thrustLocked || (rawThrust < MIN_THRUST)) {
    setpoint->thrust = 0;
} else {
    setpoint->thrust = fminf(rawThrust, MAX_THRUST);
}
```

- `thrustLocked` 初始为 true
- 必须收到一次 `thrust == 0` 才会解锁
- `min_thrust` 默认 1000，`max_thrust` 默认 60000；可在 Web 配置页修改
- 低于 `min_thrust` 的油门输出 0；`max_thrust` 为上限
- 状态机的解锁/上锁由 stabilizer 任务根据最终 `setpoint.thrust` 更新

### 6.3 通信超时

`commander.h:35-36`：

```c
#define COMMANDER_WDT_TIMEOUT_STABILIZE  M2T(500)
#define COMMANDER_WDT_TIMEOUT_SHUTDOWN   M2T(2000)
```

- 500 ms 没收到 setpoint：自动改回水平姿态、yaw 速率 0
- 2 s 没收到：setpoint 置空，推力归零

### 6.4 急停

- `stabilizer.stop` 参数可触发急停
- `stabilizerSetEmergencyStopTimeout()` 可设置超时急停
- 急停或未解锁时调用 `powerStop()`（`stabilizer.c:317-321`）

---

## 7. 关键代码索引

| 功能 | 文件 |
|---|---|
| 1 kHz 主循环、任务调度 | `components/core/crazyflie/modules/src/stabilizer.c` |
| 姿态/速率串级 PID | `controller_pid.c`、`attitude_pid_controller.c`、`pid.c` |
| S2 PID 参数 | `components/core/crazyflie/modules/interface/pid.h` |
| 互补滤波姿态估计 | `estimator_complementary.c`、`sensfusion6.c` |
| MPU6050 采集/校准 | `sensors_mpu6050_hm5883L_ms5611.c` |
| APP 指令解析 | `crtp_commander_rpyt.c`、`commander.c` |
| 电机混控 | `power_distribution_stock.c` |
| PWM 电机驱动 | `components/drivers/general/motors/motors.c` |
| 解锁/急停 | `system.c`、`stabilizer.c` |
| 板级引脚/电机映射 | `main/Kconfig.projbuild`、`platform_cf2.c` |

---

## 8. 调试与调参建议

### 8.1 在线调 PID

通过 cfclient 修改参数（掉电不保存）：

- `pid_attitude.roll_kp/ki/kd`
- `pid_attitude.pitch_kp/ki/kd`
- `pid_attitude.yaw_kp/ki/kd`
- `pid_rate.roll_kp/ki/kd`
- `pid_rate.pitch_kp/ki/kd`
- `pid_rate.yaw_kp/ki/kd`

建议先调内环速率，再调外环角度；调参时固定飞机或拆桨，注意安全。

### 8.2 关键日志

通过 cfclient 的 Log/Plotter 观察：

- `state.attitude.roll/pitch/yaw`
- `controller.cmd_roll/pitch/yaw/thrust`
- `controller.actuatorThrust`
- `motor.m1/m2/m3/m4`
- `pid_rate.roll_outP/I/D`
- `pid_attitude.roll_outP/I/D`

### 8.3 S2 注意事项

- 默认互补滤波，Kalman 用于光流定点
- 无气压计/光流时只能稳定模式
- PID 参数是 S2 专用版本，和 ESP32 老板不同
- 当前构建 DIRAM 使用率约 99.35%，只剩约 1.1 KB；增加功能或开启 USB 控制台前要先评估内存

---

## 9. 正式解锁状态机

代码：`components/core/crazyflie/modules/src/arm_state.c`，集成在
`crtp_commander_rpyt.c`、`stabilizer.c`、`system.c`。

- 上电默认未解锁；`systemSetArmed(true)` 被忽略，解锁只由油门状态机拥有。
- APP 先发 0 油门解锁 `thrustLocked`，之后油门 > 0 → 解锁。
- 油门为 0 持续 1 秒 → 上锁。
- 遥控失联（commander 看门狗超时）→ 油门归零 → 上锁。
- 急停/严重低电量/传感器自检失败 → 上锁；自检失败时不启动飞控。
- Service 模式不初始化飞控，`armed` 强制为 false。

## 10. OTA 与 Service 模式

代码：`components/service_mode/`、`partitions_ota_ab.csv`、`main/main.c`。

- AB-only：`ota_0` @0x20000，`ota_1` @0x200000，各 1.875 MiB，无 factory。
- 正常模式不启动 HTTP；Service 模式不启动飞控/传感器/电机。
- Service 入口：
  - SW1 长按 3 秒（GPIO0/GPIO1 都检查），或
  - CRTP 参数 `system.service=1`（`tools/service_enter.py`）。
  - 两者都要求未解锁 + 电机实际停转；写入一次性 NVS 标志后重启。
- Service Wi-Fi 为 APSTA：SoftAP + 已保存 STA；HTTP 同时监听
  `192.168.43.42` 和 STA IP。
- Web 后台：`service_http.c` + 嵌入式 `index.html`；Basic Auth；配置存
  `wifi_cfg` NVS。
- OTA：上传应用镜像到非活动槽，检查 `project_name/version`，`esp_ota_end`
  校验后切换启动槽；新固件自检通过后
  `esp_ota_mark_app_valid_cancel_rollback()` 并写 `active_flight_slot`。
  未确认就复位会由 bootloader 回滚旧槽。
- 详细操作和验收表见 `docs/zh_CN/ota_service_guide.md`。

## 11. Web 配置如何进入飞控

- `main` 在正常启动、飞控任务创建前从 `wifi_cfg` 读取 `drone_config_t`，
  映射为堆上的 `flight_config_t`，通过 `flightConfigSet()` 发布；不新增
  大块静态配置。
- `attitude_pid_controller.c` 在初始化时覆盖姿态环/速率环 kp/ki/kd。
- `controller_pid.c` 把 trim 加到送入姿态 PID 的局部期望角并夹到
  `max_angle`；不会修改持续累加的 `attitudeDesired`。
- `crtp_commander_rpyt.c` 夹紧最大角度、最大 yaw 速率、最大/最小推力，
  并在初始化时把 `x_mode` 映射到 X/Plus `yawMode`。
- 运行期仍可通过 CRTP 参数（`pid_attitude.*`、`pid_rate.*`、
  `flightmode.*`）覆盖；下次启动会重新应用 Web 配置。

---

## 附录：当前构建基线

| 项目 | 值 |
|---|---|
| ESP-IDF | v5.5.6 |
| Target | `esp32s2` |
| 板型 | `CONFIG_TARGET_ESP32_S2_DRONE_V1_2=y` |
| 固件大小 | 1,006,560 B（约 982 KB） |
| 应用分区 | AB-only，每槽 1.875 MiB，剩余约 49% |
| Flash 配置 | 4 MB，自定义 AB 分区表 |
| DIRAM | 171,512 / 172,032 B（剩余 520 B） |
| 正常模式 Free heap | 约 36,108 B |
| Service 模式 Free heap | 约 44,804 B（HTTPD 16 KB 栈） |
| PWM | 15 kHz，8 位 |
| 电机引脚 | M1=GPIO5，M2=GPIO6，M3=GPIO3，M4=GPIO4 |
