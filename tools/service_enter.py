#!/usr/bin/env python3
"""Enter ESP-Drone Service mode over the LAN via a CRTP parameter write.

Usage:
    python3 tools/service_enter.py --host 10.40.1.171

The drone must be disarmed with motors idle. The firmware only honours the
request in that state, then sets the one-shot NVS flag and reboots.
"""

import argparse
import socket
import sys

CRTP_PORT_PARAM = 0x02
CRTP_CHANNEL_MISC = 0x03
MISC_SETBYNAME = 0x00
PARAM_UINT8 = 0x08


def build_packet() -> bytes:
    payload = (
        bytes([(CRTP_PORT_PARAM << 4) | CRTP_CHANNEL_MISC, MISC_SETBYNAME])
        + b"system\0service\0"
        + bytes([PARAM_UINT8, 0x01])
    )
    return payload + bytes([sum(payload) & 0xFF])


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host", required=True, help="drone LAN or SoftAP IP")
    parser.add_argument("--port", type=int, default=2390, help="CRTP UDP port")
    args = parser.parse_args()

    packet = build_packet()
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        sock.sendto(packet, (args.host, args.port))
    finally:
        sock.close()

    print(f"sent system.service=1 to {args.host}:{args.port}")
    print("watch the drone log for 'service command received'")
    return 0


if __name__ == "__main__":
    sys.exit(main())
