#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
OUT_DIR="${TMPDIR:-/tmp}/opencode/drone-host-tests"
mkdir -p "$OUT_DIR"

cc -std=c11 -Wall -Wextra -Werror \
   -I "$ROOT/components/core/crazyflie/modules/interface" \
   "$ROOT/tools/test/test_arm_state.c" \
   "$ROOT/components/core/crazyflie/modules/src/arm_state.c" \
   -o "$OUT_DIR/test_arm_state"
"$OUT_DIR/test_arm_state"
echo "arm_state host test: PASS"

cc -std=c11 -Wall -Wextra -Werror \
   -I "$ROOT/components/wifi_manager/include" \
   "$ROOT/tools/test/test_wifi_profiles.c" \
   "$ROOT/components/wifi_manager/wifi_profile_store.c" \
   -o "$OUT_DIR/test_wifi_profiles"
"$OUT_DIR/test_wifi_profiles"
echo "wifi_profile host test: PASS"

cc -std=c11 -Wall -Wextra -Werror \
   -I "$ROOT/components/core/crazyflie/modules/interface" \
   -I "$ROOT/components/core/crazyflie/utils/interface" \
   "$ROOT/tools/test/test_flight_config.c" \
   "$ROOT/components/core/crazyflie/modules/src/flight_config.c" \
   -lm -o "$OUT_DIR/test_flight_config"
"$OUT_DIR/test_flight_config"
echo "flight_config host test: PASS"

cc -std=c11 -Wall -Wextra -Werror \
   -I "$ROOT/components/service_mode/include" \
   "$ROOT/tools/test/test_config_validate.c" \
   "$ROOT/components/service_mode/config_validate.c" \
   -lm -o "$OUT_DIR/test_config_validate"
"$OUT_DIR/test_config_validate"
echo "config_validate host test: PASS"

cc -std=c11 -Wall -Wextra -Werror \
   -I "$ROOT/components/service_mode/include" \
   "$ROOT/tools/test/test_battery_model.c" \
   "$ROOT/components/service_mode/battery_model.c" \
   -lm -o "$OUT_DIR/test_battery_model"
"$OUT_DIR/test_battery_model"
echo "battery_model host test: PASS"
