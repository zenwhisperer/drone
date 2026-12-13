#!/usr/bin/env python3
"""Bench-only arm/disarm timing test over the CRTP UDP link.

Props MUST be off. The drone must be in normal flight mode, connected to the
same LAN, and the script becomes the current CRTP peer (the Android app can
reconnect afterwards by sending its own packets).

Run with a serial capture active and look for the stabilizer's "Armed=0/1"
lines:
    python3 tools/test/test_arm_live.py --host 10.40.1.171
"""

import argparse
import socket
import struct
import time

CRTP_PORT_SETPOINT = 0x03
CRTP_LEGACY_CHANNEL = 0x00


def packet(thrust: int) -> bytes:
    payload = bytes([(CRTP_PORT_SETPOINT << 4) | CRTP_LEGACY_CHANNEL])
    payload += struct.pack("<fffH", 0.0, 0.0, 0.0, thrust)
    return payload + bytes([sum(payload) & 0xFF])


def send_phase(sock, host: str, port: int, thrust: int, seconds: float) -> None:
    print(f"t={time.monotonic():.2f}s thrust={thrust} for {seconds:.1f}s",
          flush=True)
    end = time.monotonic() + seconds
    data = packet(thrust)
    while time.monotonic() < end:
        sock.sendto(data, (host, port))
        time.sleep(0.02)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host", required=True)
    parser.add_argument("--port", type=int, default=2390)
    parser.add_argument("--thrust", type=int, default=1200,
                        help="low thrust just above min_thrust (default 1200)")
    args = parser.parse_args()

    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        send_phase(sock, args.host, args.port, 0, 0.6)
        send_phase(sock, args.host, args.port, args.thrust, 0.6)   # arm
        send_phase(sock, args.host, args.port, 0, 0.5)             # still armed
        send_phase(sock, args.host, args.port, 0, 0.7)             # >1 s -> disarm
        send_phase(sock, args.host, args.port, args.thrust, 0.5)   # re-arm
        print(f"t={time.monotonic():.2f}s stop sending (link loss)", flush=True)
        time.sleep(1.0)
    finally:
        sock.close()

    print("expected serial: Armed=1, Armed=0, Armed=1, Armed=0", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
