#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
BUILD_DIR="${BUILD_DIR:-$ROOT/build-ota}"
PORT="${PORT:-/dev/ttyUSB0}"
DO_ERASE=0
ASSUME_YES=0

usage() {
    cat <<EOF
Usage: $0 [-p PORT] [--erase] [--yes]

  -p PORT   serial port (default: $PORT)
  --erase   erase the whole flash first (destroys NVS, Wi-Fi profiles and both
            OTA slots); asks for confirmation unless --yes is also given
  --yes     skip the interactive confirmation for --erase

Without --erase this writes bootloader, partition table, otadata and ota_0, but
leaves nvs and wifi_cfg intact.
EOF
}

while [ $# -gt 0 ]; do
    case "$1" in
        -p|--port) PORT="$2"; shift 2 ;;
        --erase) DO_ERASE=1; shift ;;
        --yes) ASSUME_YES=1; shift ;;
        -h|--help) usage; exit 0 ;;
        *) echo "unknown argument: $1" >&2; usage; exit 1 ;;
    esac
done

check_ab_sdkconfig() {
    local cfg="$ROOT/sdkconfig"
    if [ ! -f "$cfg" ]; then
        echo "ERROR: missing $cfg; run 'idf.py -D IDF_TARGET=esp32s2 reconfigure' first." >&2
        exit 1
    fi
    grep -q 'CONFIG_ESPTOOLPY_FLASHSIZE_4MB=y' "$cfg" || {
        echo "ERROR: sdkconfig is not 4 MB; refusing to flash." >&2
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

APP="$BUILD_DIR/ESPDrone.bin"
if [ ! -f "$APP" ]; then
    echo "== No build found, building first =="
    idf.py -B "$BUILD_DIR" -D IDF_TARGET=esp32s2 build
fi

if [ "$DO_ERASE" -eq 1 ]; then
    echo "WARNING: erase-flash destroys NVS, the 3 Wi-Fi profiles and both OTA slots."
    echo "         The drone will need Wi-Fi provisioning again."
    if [ "$ASSUME_YES" -ne 1 ]; then
        printf "Type ERASE to continue: "
        read -r answer
        [ "$answer" = "ERASE" ] || { echo "aborted"; exit 1; }
    fi
    idf.py -B "$BUILD_DIR" -p "$PORT" erase-flash
fi

echo "== Flashing bootloader, partition table, otadata and ota_0 =="
idf.py -B "$BUILD_DIR" -p "$PORT" flash

echo "== Verifying application image =="
python -m esptool --chip esp32s2 image_info "$APP" | tee /tmp/espdrone-image-info.txt
grep -q "Checksum: .*valid" /tmp/espdrone-image-info.txt
grep -q "Validation Hash: .*valid" /tmp/espdrone-image-info.txt

echo
echo "Flash complete. Open the serial log at 115200 baud."
echo "Normal flight mode starts automatically after a fresh boot."
