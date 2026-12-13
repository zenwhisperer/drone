#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
OUT="${TMPDIR:-/tmp}/opencode/arm-state-test"
mkdir -p "$(dirname "$OUT")"

cc -std=c11 -Wall -Wextra -Werror \
   -I "$ROOT/components/core/crazyflie/modules/interface" \
   "$ROOT/tools/test/test_arm_state.c" \
   "$ROOT/components/core/crazyflie/modules/src/arm_state.c" \
   -o "$OUT"

"$OUT"
echo "arm_state host test: PASS"
