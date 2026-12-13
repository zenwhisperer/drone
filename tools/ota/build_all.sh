#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
BUILD_DIR="${BUILD_DIR:-$ROOT/build-ota}"
DIST_DIR="${DIST_DIR:-$ROOT/dist}"
MAX_APP_SIZE=$((0x1e0000)) # one 1.875 MiB OTA slot

check_ab_sdkconfig() {
    local cfg="$ROOT/sdkconfig"
    if [ ! -f "$cfg" ]; then
        echo "ERROR: missing $cfg; run 'idf.py -D IDF_TARGET=esp32s2 reconfigure' first." >&2
        exit 1
    fi
    grep -q 'CONFIG_ESPTOOLPY_FLASHSIZE_4MB=y' "$cfg" || {
        echo "ERROR: sdkconfig is not 4 MB; refusing to build a wrong image." >&2
        exit 1
    }
    grep -q 'CONFIG_PARTITION_TABLE_CUSTOM_FILENAME="partitions_ota_ab.csv"' "$cfg" || {
        echo "ERROR: sdkconfig does not use partitions_ota_ab.csv." >&2
        exit 1
    }
    grep -q 'CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y' "$cfg" || {
        echo "ERROR: sdkconfig has OTA rollback disabled." >&2
        exit 1
    }
}

check_ab_sdkconfig

if ! command -v idf.py >/dev/null 2>&1; then
    if [ -f "$HOME/esp/idf-env.sh" ]; then
        # shellcheck disable=SC1091
        source "$HOME/esp/idf-env.sh"
    else
        echo "idf.py not found. Source your ESP-IDF export.sh first." >&2
        exit 1
    fi
fi

echo "== Building ESP-Drone (esp32s2) =="
echo "build dir: $BUILD_DIR"
idf.py -B "$BUILD_DIR" -D IDF_TARGET=esp32s2 build

APP="$BUILD_DIR/ESPDrone.bin"
if [ ! -f "$APP" ]; then
    echo "missing $APP" >&2
    exit 1
fi

SIZE=$(wc -c < "$APP")
echo "app size: $SIZE bytes (slot limit $MAX_APP_SIZE)"
if [ "$SIZE" -gt "$MAX_APP_SIZE" ]; then
    echo "ERROR: app exceeds one OTA slot" >&2
    exit 1
fi

mkdir -p "$DIST_DIR"
cp "$APP" "$DIST_DIR/ESPDrone.bin"
echo "OTA image: $DIST_DIR/ESPDrone.bin"
sha256sum "$DIST_DIR/ESPDrone.bin"

echo
echo "Next:"
echo "  Service mode page -> upload $DIST_DIR/ESPDrone.bin"
echo "  or: $ROOT/tools/ota/flash_bootstrap.sh -p /dev/ttyUSB0"
