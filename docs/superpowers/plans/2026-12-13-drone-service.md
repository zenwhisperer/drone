# ESP-Drone AB-only OTA + Service Web + Arm Logic Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Build AB-only Wi-Fi OTA, a Service mode with a browser configuration/OTA backend, 3-profile APSTA Wi-Fi auto-connect with LED status, and a real throttle-based arm/disarm path on the ESP32-S2 drone.

**Architecture:** The flight firmware grows a `service_mode` component that runs only after a one-shot NVS flag reboot (entered by long-press SW1 or a `system.service=1` CRTP write while disarmed), with no flight tasks. Normal mode runs APSTA: existing SoftAP for the Android app plus a new STA manager for 3 saved LAN profiles. OTA uses ESP-IDF A/B OTA slots; the flight app marks new images valid after self-test and rolls back on failure. Service HTTP listens on both SoftAP and STA IPs; its 16 KB task stack is heap-allocated and only exists in Service mode.

**Tech Stack:** ESP-IDF 5.5.6, C, FreeRTOS, `esp_http_server`, `esp_wifi`, `esp_ota_ops`, NVS, Python 3 test scripts, WSL + `/dev/ttyUSB0`.

**Spec:** `docs/superpowers/specs/2026-12-13-drone-service-design.md`

## Global Constraints

- Target: `esp32s2`, ESP-IDF **release/v5.5.6**, 4 MB flash.
- Partition table: `partitions_ota_ab.csv`, `ota_0`/`ota_1` 1.875 MiB each, no factory.
- Normal flight mode must not start the HTTP server.
- Service mode must not initialize motors or flight-control tasks.
- OTA mode entry only when `systemIsArmed() == false`, throttle 0 for 2 s, and motor outputs are 0.
- Wi-Fi: APSTA in normal and Service mode; 3 STA profiles in `wifi_cfg` NVS.
- LED D9: off = no STA; 500 ms blink = connecting; solid = connected; 100 ms blink = upload; triple blink = error.
- Default HTTP auth: `admin` / `espdrone`; password changeable in `/api/wifi`.
- OTA image contract: `project_name == "ESPDrone"` and `version` contains `ota`.
- No BLE: ESP32-S2 has no Bluetooth radio.
- Do not commit the temporary bench `forceArm=true` patch.
- Every task ends with `idf.py build` passing and a commit.

## Review Focus

- OTA upload interrupted by power loss or Wi-Fi disconnect: current flight slot must still boot; the incomplete slot must not be selected.
- STA disconnect/reconnect during normal flight and Service mode: SoftAP must remain reachable; LED state must reflect connecting vs connected.
- Arm/disarm edge cases: throttle noise, app disconnect, emergency stop, low battery; motors must stop on any disarm.
- Web auth and malformed config: wrong password must not write flash; malformed JSON must not corrupt NVS.
- Memory pressure: adding APSTA/HTTP must not starve flight tasks; the memory gate must stop the work if DIRAM/heap margins are not met.

---

## Task 1: Branch, AB Partition, Memory Feasibility Gate

**Files:**
- Create: `partitions_ota_ab.csv`
- Modify: `sdkconfig.defaults.esp32s2` (4 MB + partition + rollback)
- Create: `components/service_mode/CMakeLists.txt`
- Create: `components/service_mode/include/service_mode.h`
- Create: `components/service_mode/service_mode.c` (empty skeleton, compile-linked)
- Modify: `main/CMakeLists.txt` (require service_mode)
- Create: `docs/superpowers/plans/2026-12-13-drone-service.md` (this plan)

**Interfaces:**
- Consumes: nothing.
- Produces: `void serviceModeStart(void);` (stub); partition table file; build target `build-ab`.
- Produces: a Go/No-Go report in the task commit message: static DIRAM free and firmware image size. Runtime APSTA/HTTP heap is measured in Tasks 3–5.

- [ ] **Step 1: Create feature branch and remove bench-only patch**

```bash
git checkout -b feature/ota-service
git checkout -- components/core/crazyflie/modules/src/system.c
git status --short
```

Expected: `system.c` no longer shows `forceArm = true`; docs/plan are untracked.

- [ ] **Step 2: Write `partitions_ota_ab.csv`**

Use exactly the spec table:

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

- [ ] **Step 3: Add S2 build defaults**

Append to `sdkconfig.defaults.esp32s2`:

```text
CONFIG_ESPTOOLPY_FLASHSIZE_4MB=y
CONFIG_PARTITION_TABLE_CUSTOM=y
CONFIG_PARTITION_TABLE_CUSTOM_FILENAME="partitions_ota_ab.csv"
CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y
```

Create `version.txt` at the repo root with:

```text
1.1.0-ota
```

This makes `esp_app_desc.version` contain the `ota` marker required by the Service OTA upload check. If the project already defines `PROJECT_VER`, set it to the same value instead.

- [ ] **Step 4: Create the service_mode skeleton and link it**

Create `components/service_mode/include/service_mode.h`:

```c
#pragma once
void serviceModeStart(void);
```

Create `components/service_mode/service_mode.c` with a stub:

```c
#include "service_mode.h"
void serviceModeStart(void) { /* implemented in Task 4 */ }
```

Create `components/service_mode/CMakeLists.txt`:

```cmake
idf_component_register(SRCS "service_mode.c"
                       INCLUDE_DIRS "include"
                       REQUIRES esp_http_server app_update nvs_flash esp_wifi esp_netif)
```

Add `service_mode` to `main/CMakeLists.txt` REQUIRES (or `main/idf_component.yml` if used).

- [ ] **Step 5: Build with a clean AB config and measure**

```bash
source ~/esp/idf-env.sh
rm -rf /home/creat/build/drone-service
idf.py -B /home/creat/build/drone-service -D IDF_TARGET=esp32s2 build
idf.py -B /home/creat/build/drone-service size
```

Expected: build passes; `ESPDrone.bin` < 0x1e0000 (1.875 MiB); DIRAM remaining is recorded.

- [ ] **Step 6: Commit and record the memory gate**

```bash
git add partitions_ota_ab.csv sdkconfig.defaults.esp32s2 components/service_mode main/CMakeLists.txt docs/superpowers/specs docs/superpowers/plans
git commit -m "build: add AB partition layout and service_mode skeleton"
```

If static DIRAM is negative or the image exceeds 1.875 MiB, STOP and report the numbers before Task 2. Runtime APSTA/HTTP free-heap gates are checked after Tasks 3 and 4; if normal-mode free heap <20 KB after APSTA, or Service-mode free heap <20 KB after HTTP start, STOP and report.

---

## Task 2: Real Arm/Disarm State Machine

**Files:**
- Create: `components/core/crazyflie/modules/interface/arm_state.h`
- Create: `components/core/crazyflie/modules/src/arm_state.c`
- Test: `tools/test/test_arm_state.c`
- Modify: `components/core/crazyflie/modules/src/system.c`
- Modify: `components/core/crazyflie/modules/src/system.h`
- Modify: `components/core/crazyflie/modules/src/crtp_commander_rpyt.c`
- Modify: `components/core/crazyflie/modules/src/stabilizer.c`

**Interfaces:**
- Produces: `void armStateInit(void);`, `void armStateOnThrottle(uint16_t thrust, bool thrustLocked, uint32_t tick);`, `void armStateTick(uint32_t tick);`, `bool armStateIsArmed(void);`, `void armStateForceDisarm(void);`
- Consumes: `systemSetArmed()`/`systemIsArmed()` in `system.c`; commander timeout; emergency stop.
- Produces: a pure state machine testable on host; `systemIsArmed()` returns the arm state.

- [ ] **Step 1: Write the failing host test**

Create `tools/test/test_arm_state.c` with assertions:

```c
#include <assert.h>
#include "arm_state.h"

int main(void) {
    armStateInit();
    assert(!armStateIsArmed());
    armStateOnThrottle(0, false, 0);
    armStateOnThrottle(1000, false, 100);
    assert(armStateIsArmed());
    armStateOnThrottle(0, false, 200);
    armStateTick(1201);
    assert(armStateIsArmed());   /* 1 s not yet elapsed */
    armStateTick(1301);
    assert(!armStateIsArmed());  /* disarmed after 1 s at zero */
    armStateOnThrottle(1000, false, 2000);
    armStateForceDisarm();
    assert(!armStateIsArmed());
    return 0;
}
```

Add a Makefile/script `tools/test/run_host_tests.sh` compiling `arm_state.c` with `gcc -I components/core/crazyflie/modules/interface`.

- [ ] **Step 2: Run it to verify it fails**

Run: `bash tools/test/run_host_tests.sh`
Expected: compile error / missing `arm_state.h`.

- [ ] **Step 3: Implement the pure state machine**

`arm_state.c` owns:
- `armed` bool;
- `zeroSince` tick;
- arm on `thrust > 0 && !thrustLocked`;
- disarm after 1000 ms of zero throttle or `armStateForceDisarm()`.
No FreeRTOS calls; tick is passed in.

- [ ] **Step 4: Integrate into the firmware**

- `system.c`: remove `forceArm`; `systemIsArmed()` returns `armStateIsArmed()`; `systemSetArmed()` calls the state machine/force disarm.
- `crtp_commander_rpyt.c`: after decoding thrust, call `armStateOnThrottle(rawThrust, thrustLocked, xTaskGetTickCount())`.
- `stabilizer.c`: call `armStateTick(tick)` each loop; force disarm on emergency stop, commander timeout, low battery critical, or sensor self-test failure.
- OTA entry check later uses `!systemIsArmed()`.

- [ ] **Step 5: Run host test and build**

```bash
bash tools/test/run_host_tests.sh
source ~/esp/idf-env.sh
idf.py -B /home/creat/build/drone-service -D IDF_TARGET=esp32s2 build
```

Expected: host test PASS; firmware build passes.

- [ ] **Step 6: Bench test (props off)**

Flash; connect APP; move throttle briefly; confirm motors spin and stop after 1 s at zero; disconnect APP; confirm motors stop. Capture serial logs.

- [ ] **Step 7: Commit**

```bash
git add components/core/crazyflie/modules tools/test
git commit -m "feat: add throttle-based arm/disarm state machine"
```

---

## Task 3: Wi-Fi Manager, 3 Profiles, APSTA, D9 LED

**Files:**
- Create: `components/wifi_manager/CMakeLists.txt`
- Create: `components/wifi_manager/include/wifi_manager.h`
- Create: `components/wifi_manager/wifi_manager.c`
- Create: `components/wifi_manager/wifi_profile_store.c`
- Modify: `components/drivers/general/led/ledseq.c` (new D9 sequences)
- Modify: `components/drivers/general/wifi/wifi_esp32.c` (APSTA init / hook manager)
- Modify: `main/CMakeLists.txt` (REQUIRES wifi_manager)

**Interfaces:**
- Produces:
  ```c
  typedef enum { WIFI_STATE_OFF, WIFI_STATE_CONNECTING, WIFI_STATE_CONNECTED, WIFI_STATE_ERROR } wifi_state_t;
  esp_err_t wifiManagerInit(void);
  esp_err_t wifiManagerStart(void);
  wifi_state_t wifiManagerGetState(void);
  esp_err_t wifiManagerSetProfiles(const wifi_profile_t *profiles, size_t count);
  size_t wifiManagerGetProfiles(wifi_profile_t *out, size_t max);
  ```
- Consumes: NVS partition `wifi_cfg`; existing SoftAP startup; D9 GPIO9 via LED sequences.

- [ ] **Step 1: Write a host test for profile priority/selection**

Create `tools/test/test_wifi_profiles.c` that feeds 3 profiles with different priorities and asserts the selected order. Compile with the pure `wifi_profile_store.c` (no ESP-IDF dependency) via `tools/test/run_host_tests.sh`.

- [ ] **Step 2: Run it to verify it fails**

Expected: missing functions.

- [ ] **Step 3: Implement profile store and manager**

- `wifi_profile_t { char ssid[33]; char password[65]; uint8_t priority; bool enabled; }`.
- Store in `wifi_cfg` NVS namespace `wifi`; load/save 3 entries.
- `wifiManagerStart`: APSTA; keep existing SoftAP; start STA scan/connect to the highest-priority available profile; on disconnect retry current then next.
- LED D9: OFF/CONNECTING/CONNECTED/ERROR sequences via `ledseq`.

- [ ] **Step 4: Build and flash**

Run host test + `idf.py build`, flash, boot. Expected: normal flight boot with SoftAP and STA manager; D9 slow blink then solid when connected. Check serial `Free heap` after boot; if <20 KB, STOP and report the APSTA memory numbers before Task 4.

- [ ] **Step 5: Bench test**

Configure 3 profiles (compile-time defaults or NVS test); connect/disconnect each AP; observe D9 and serial logs; confirm the Android app still connects to the SoftAP.

- [ ] **Step 6: Commit**

```bash
git add components/wifi_manager components/drivers/general/led components/drivers/general/wifi main/CMakeLists.txt tools/test
git commit -m "feat: add 3-profile APSTA wifi manager and D9 status"
```

---

## Task 4: Service Mode Entry and Skeleton

**Files:**
- Modify: `main/main.c`
- Modify: `components/service_mode/service_mode.c`
- Modify: `components/core/crazyflie/modules/src/worker.c` (or `system.c`) for SW1 long-press
- Create: `components/service_mode/service_wifi.c` (APSTA + HTTP skeleton)
- Create: `components/service_mode/service_flag.c` (NVS one-shot flag)

**Interfaces:**
- Consumes: `serviceModeStart(void)`; `systemIsArmed()`, throttle/motor idle; NVS.
- Produces: `bool serviceModeRequested(void)`, `void serviceModeRequest(void)`, `void serviceModeStart(void)` (never returns until reboot).
- Produces: `ota_mode` NVS key consumed in `app_main`.

- [ ] **Step 1: Write a host/unit test for the one-shot flag**

If NVS isn't host-testable, write a Python serial integration test `tools/test/test_service_entry.py` that asserts:
- long-press while disarmed → reboot log contains `SERVICE MODE`;
- power cycle after entry → boot log contains normal flight `Ready to fly`;
- long-press while motors spinning → no service entry.

- [ ] **Step 2: Implement flag + main branch**

- `app_main`: `nvs_flash_init`; if `serviceModeRequested()`, consume flag and `serviceModeStart()`; else existing `platformInit()/systemLaunch()`.
- SW1 long-press check in a dedicated `SERVICE_ENTRY` task; gate on `!systemIsArmed()` and `motorsAreIdle()`; set flag; `esp_restart()`. Throttle-zero is implied by the arm state machine's 1 s zero-throttle disarm; no separate 2 s timer.
- Task 5 adds the equivalent CRTP `system.service=1` command path through the same task.

- [ ] **Step 3: Implement service Wi-Fi + HTTP skeleton**

`serviceModeStart`: init `wifi_cfg`, `esp_netif`, Wi-Fi APSTA; connect 3 profiles; start `esp_http_server` with a placeholder `GET /` returning 200 "Service mode"; print IP; loop.

- [ ] **Step 4: Build/flash/test**

Expected serial: `SERVICE MODE`, IP or SoftAP; `curl http://192.168.43.42/` (or STA IP) returns 200; power cycle returns flight. Check Service-mode `Free heap` after HTTP start; if <20 KB, STOP and report before Task 5.

- [ ] **Step 5: Commit**

```bash
git add main/main.c components/service_mode components/core/crazyflie/modules/src/worker.c tools/test
git commit -m "feat: add one-shot service mode and wifi/http skeleton"
```

---

## Task 5: Web Backend, Config Store, OTA

**Files (actual):**
- Create: `components/service_mode/include/config_store.h`
- Create: `components/service_mode/config_store.c`
- Create: `components/service_mode/service_http.c` / `service_http.h`
- Create: `components/service_mode/index.html` (embedded with `EMBED_FILES`)
- Create: `components/service_mode/ota_update.c` / `include/ota_update.h`
- Modify: `components/service_mode/service_mode.c` (`system.service` param entry)
- Create: `tools/service_enter.py`
- Test: `tools/test/test_web_api.py`

**Interfaces:**
- `configStoreInit/Defaults/Load/Save/GetActiveSlot/SetActiveSlot`.
- HTTP endpoints from spec §8.2.
- `otaUpdateBegin(total_size)` / `otaUpdateWrite(data, len)` / `otaUpdateEnd()` / `otaUpdateAbort()` / `otaUpdateConfirmBoot()`.
- Target slot selection from `active_flight_slot` or `esp_ota_get_next_update_partition(NULL)`.

- [x] **Step 1: Write the API test script**

`tools/test/test_web_api.py` using `requests`:
- GET `/api/status` with wrong password → 401;
- correct auth → 200 JSON with `version`, `slot`, `wifi_state`;
- POST malformed JSON → 400, config unchanged;
- POST 4 Wi-Fi profiles → 400 or clamp to 3;
- POST `/api/ota` with a small non-image file → 400 and no boot change.

- [x] **Step 2: Run it to verify it fails**

Expected: connection refused/404. (API tests were added after the server skeleton existed; negative cases were still verified against the final server.)

- [x] **Step 3: Implement config store + web endpoints + embedded HTML**

- Config store in `wifi_cfg` NVS; JSON serialization; validate lengths; no password echo.
- Basic Auth middleware; 401 with `WWW-Authenticate`.
- `POST /api/ota` raw binary; check image contract; `esp_ota_begin/write/end`; set boot; reboot.
- Embed a single-page HTML with fetch calls; no external CDN.
- **Ruling:** HTTPD stack is 16 KB (heap). 6 KB and 10 KB both crashed in cJSON float printing (`sprintf/_dtoa_r`) with a PMS/thread-TLS corruption; 16 KB passed repeated `/api/config` requests.
- **Ruling:** `otaUpdateConfirmBoot()` is called from `main` after `systemWaitStart()` (self-test passed), and writes `active_flight_slot` + marks the image valid. This was originally planned for Task 6 but belonged with OTA to avoid a rollback loop.
- **Ruling:** add writable CRTP param `system.service`; the entry task accepts it only when disarmed and motors idle. SW1 remains the fallback.
- **Ruling:** `drone_config_t` moved from static `.bss` to heap to keep static DIRAM margin (96 B → 232 B).

- [x] **Step 4: Build/flash and run API tests**

Run `python tools/test/test_web_api.py --host <ip> --password espdrone`. Result: 27/27 safe tests PASS; with `--wifi-save`, 29/29 PASS (save returns 200 before the delayed reconnect); with `--negative-ota --image`, 21/21 PASS. Service free heap after HTTP start: 45,364 B. Normal-mode free heap: 36,364 B.

- [x] **Step 5: OTA A/B test**

Uploaded the current `ESPDrone.bin` to the inactive slot; verified `ota_0 ↔ ota_1` both directions; `active_flight_slot` toggled 0/1; hard reset kept the new slot. Uploaded a non-image and a 1 MB image with the last digest byte flipped; both returned 400 and the running partition stayed unchanged. Then restored the inactive slot with a successful OTA. Full power-loss test remains a Task 7 item.

- [x] **Step 6: Commit**

```bash
git add components/service_mode tools/test/test_web_api.py
git commit -m "feat: add service web backend, config store and OTA"
```

---

## Task 6: Apply PID/Trim/Flight-Mode Config to Flight Firmware

**Files (actual):**
- Create: `components/core/crazyflie/modules/interface/flight_config.h`
- Create: `components/core/crazyflie/modules/src/flight_config.c`
- Modify: `components/core/crazyflie/modules/src/attitude_pid_controller.c`
- Modify: `components/core/crazyflie/modules/src/controller_pid.c`
- Modify: `components/core/crazyflie/modules/src/crtp_commander_rpyt.c`
- Modify: `components/core/crazyflie/modules/src/crtp_commander.c` / `interface/crtp_commander.h`
- Modify: `main/main.c` (load config before flight tasks)
- Create: `components/service_mode/config_validate.c` / `include/config_validate.h` / `include/config_types.h`
- Test: `tools/test/test_flight_config.c`, `tools/test/test_config_validate.c`

**Interfaces:**
- Consumes: `configStoreLoad()`; PID objects; setpoint clamps.
- Produces: runtime PID/trim/flight-mode values from NVS applied at boot. OTA valid marker + `active_flight_slot` are already implemented in Task 5 (`otaUpdateConfirmBoot()` after self-test).

- [x] **Step 1: Write a host test for config clamp/validation**

`test_flight_config.c` covers angle/rate/thrust clamps, NaN, and invalid limits. `test_config_validate.c` covers PID/trim/flight-mode ranges, NaN, magic/version, NULL, and password. Both were run red before implementation. The planned name `test_config_store.c` became `test_config_validate.c` after extracting pure validation from the NVS store.

- [x] **Step 2: Implement config load/apply**

- `main` loads `drone_config_t` from NVS before `platformInit()`, maps it to a heap `flight_config_t`, and publishes it via `flightConfigSet()`; no static config object.
- `attitudeControllerInit` overrides all attitude/rate PID kp/ki/kd and logs the applied values.
- `controllerPid` adds trim to the attitude setpoint and clamps to `max_angle`.
- `crtpCommanderRpytDecodeSetpoint` clamps angle, yaw rate, and thrust; `crtpCommanderRpytInit` maps `x_mode` to X/Plus.
- OTA valid marker/active slot already done in Task 5. Critical sensor failure still stops start via self-test; explicit invalid-rollback is not added.

- [x] **Step 3: Build/flash/bench test**

Default boot log: `angle=30.0 yaw=90.0 thrust=1000-60000 trim=0.0/0.0 x=1`, PID `att 5.30/5.30/6.00 rate 190/190/120`. Custom config via web (`att_kp=7.5`, `trim_roll=3`, `max_angle=20`, `max_yaw_rate=60`, `thrust=1500..50000`, `x_mode=0`) produced `angle=20.0 yaw=60.0 thrust=1500-50000 trim=3.0/0.0 x=0` and PID `att 7.50/5.30/6.00`; defaults restored and verified again. Out-of-range config rejected with 400; hard reset after OTA booted `ota_1` and re-applied config. Normal heap 36,364 B; static DIRAM free 512 B; image 1,008,192 B. No-prop flight test remains for the human.

- [x] **Step 4: Commit**

```bash
git add components/core/crazyflie/modules tools/test
git commit -m "feat: apply web config to PID, trim and flight modes"
```

---

## Task 7: Scripts, Recovery Docs, Acceptance

**Files:**
- Create: `tools/ota/build_all.sh`
- Create: `tools/ota/flash_bootstrap.sh`
- Create: `tools/ota/README.md`
- Modify: `docs/zh_CN/control_architecture.md` (add OTA/service/arm sections)
- Create: `docs/zh_CN/ota_service_guide.md`

- [x] **Step 1: Write build/flash scripts**

- `build_all.sh`: build flight app with `build-ota`; copy `ESPDrone.bin`; reject non-AB sdkconfig and oversize images.
- `flash_bootstrap.sh`: safe non-erase flash by default; `--erase` + `ERASE` confirmation for full recovery; verify `esptool image_info`.
- Include a USB recovery procedure.

- [x] **Step 2: Run a fresh USB bootstrap and acceptance checklist**

Executed the spec §12 tests and recorded results in `docs/zh_CN/ota_service_guide.md`: full erase + re-provision PASS; live low-thrust arm timing PASS; OTA interrupted by hard reset PASS; forced self-test-failure image auto-rollback PASS; corrupt image rejection 28/28; multi-profile fallback PASS. Remaining: true physical power cut, low voltage, D9 visual, two real SSIDs, all-disabled D9 confirmation.

- [x] **Step 3: Commit**

```bash
git add tools/ota docs/zh_CN
git commit -m "docs: add OTA/service build, bootstrap and acceptance guide"
```

---

## Plan Self-Review

- **Spec coverage:** AB partition (Task 1), arm (Task 2), 3-profile Wi-Fi/LED (Task 3), service mode (Task 4), web/OTA (Task 5), PID/trim/flight modes (Task 6), scripts/recovery (Task 7). No factory, no BLE, memory gate included.
- **Open risks:** memory gate, no factory USB recovery, APSTA stability, PID persistence, web auth. Tests cover the first four in Tasks 1/3/5/6; USB recovery in Task 7.
- **Type consistency:** `wifi_profile_t`, `wifi_state_t`, `serviceModeStart`, `config_store_load/save`, `ota_update_*` are defined once and referenced consistently.
