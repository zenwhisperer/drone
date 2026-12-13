#!/usr/bin/env python3
"""API tests for ESP-Drone Service mode.

Run while the drone is in Service mode and reachable on the LAN:
    python3 tools/test/test_web_api.py --host 10.40.1.171

Add --negative-ota to test rejected uploads. Those tests erase/write the
inactive OTA slot, so the fallback image must be restored with a successful
OTA afterwards. Add --image to also test a corrupt image whose last digest
byte has been flipped.
"""

import argparse
import json
import sys
import time

import requests

DEFAULT_USER = "admin"


class Checker:
    def __init__(self) -> None:
        self.failed = 0

    def check(self, name: str, condition: bool, detail: str = "") -> None:
        if condition:
            print(f"PASS {name}")
        else:
            self.failed += 1
            print(f"FAIL {name} {detail}")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host", required=True)
    parser.add_argument("--password", default="espdrone")
    parser.add_argument("--wifi-save", action="store_true",
                        help="save the current profile and verify STA reconnect")
    parser.add_argument("--negative-ota", action="store_true",
                        help="test rejected uploads (damages the inactive slot)")
    parser.add_argument("--image", help="ESPDrone.bin for the corrupt-image test")
    parser.add_argument("--timeout", type=float, default=15.0)
    args = parser.parse_args()

    base = f"http://{args.host}"
    auth = (DEFAULT_USER, args.password)
    c = Checker()

    def get(path, credentials=auth):
        return requests.get(base + path, auth=credentials, timeout=args.timeout)

    def post(path, body, content_type="application/json", credentials=auth,
             timeout=None):
        headers = {"Content-Type": content_type}
        return requests.post(base + path, auth=credentials, data=body,
                             headers=headers, timeout=timeout or args.timeout)

    r = get("/api/status", credentials=None)
    c.check("status requires auth", r.status_code == 401, f"got {r.status_code}")

    r = get("/api/status", credentials=(DEFAULT_USER, "wrong-password"))
    c.check("wrong password rejected", r.status_code == 401, f"got {r.status_code}")

    r = requests.get(base + "/api/status",
                     headers={"Authorization": "Basic !!!"},
                     timeout=args.timeout)
    c.check("malformed auth rejected", r.status_code == 401,
            f"got {r.status_code}")

    r = get("/api/status")
    ok = r.status_code == 200
    status = r.json() if ok else {}
    c.check("status 200", ok, f"got {r.status_code}")
    c.check("status has version", bool(status.get("version")), str(status))
    c.check("status has wifi_state", "wifi_state" in status, str(status))
    c.check("status has running_partition",
            bool(status.get("running_partition")), str(status))
    c.check("status slot matches active flight slot",
            status.get("slot") in (0, 1) and
            status.get("active_flight_slot") == status.get("slot"),
            str(status))

    r = get("/")
    c.check("index served", r.status_code == 200 and "ESP-Drone Service Mode" in r.text,
            f"got {r.status_code}")

    r = requests.get(base + "/api/battery", timeout=args.timeout)
    c.check("battery requires auth", r.status_code == 401,
            f"got {r.status_code}")
    r = get("/api/battery")
    battery = r.json() if r.status_code == 200 else {}
    c.check("battery 200", r.status_code == 200, f"got {r.status_code}")
    c.check("battery has valid flag", "valid" in battery, str(battery))
    if battery.get("valid"):
        c.check("battery has voltage/percent",
                battery.get("voltage_v", 0) > 0 and
                battery.get("percent", 255) <= 90,
                str(battery))
    status_battery = status.get("battery", {})
    c.check("status includes battery", "valid" in status_battery,
            str(status))

    r = get("/api/config")
    before = r.json() if r.status_code == 200 else None
    c.check("config 200", r.status_code == 200, f"got {r.status_code}")
    if before:
        c.check("config has 3-axis arrays",
                all(len(before.get(k, [])) == 3
                    for k in ("att_kp", "att_ki", "att_kd",
                              "rate_kp", "rate_ki", "rate_kd")),
                str(before))

    r = get("/api/wifi")
    wifi = r.json() if r.status_code == 200 else {}
    c.check("wifi 200", r.status_code == 200, f"got {r.status_code}")
    c.check("wifi returns 3 slots",
            len(wifi.get("profiles", [])) == 3, str(wifi))
    c.check("wifi does not echo passwords",
            all(p.get("password", "") == "" for p in wifi.get("profiles", [])),
            str(wifi))

    r = post("/api/config", b"{not json")
    c.check("malformed config rejected", r.status_code == 400,
            f"got {r.status_code}")
    if before is not None:
        r = get("/api/config")
        c.check("config unchanged after malformed POST",
                r.status_code == 200 and r.json() == before,
                f"got {r.status_code}")

    r = post("/api/config", json.dumps({"max_angle": 20}),
             credentials=(DEFAULT_USER, "wrong-password"))
    c.check("wrong password cannot write config", r.status_code == 401,
            f"got {r.status_code}")
    if before is not None:
        r = get("/api/config")
        c.check("config unchanged after wrong-password POST",
                r.status_code == 200 and r.json() == before,
                f"got {r.status_code}")

    r = post("/api/config", b"{" + b" " * 5000)
    c.check("oversized config body rejected", r.status_code == 400,
            f"got {r.status_code}")

    r = post("/api/config", json.dumps({"max_angle": 46}))
    c.check("out-of-range config rejected", r.status_code == 400,
            f"got {r.status_code}")
    if before is not None:
        r = get("/api/config")
        c.check("config unchanged after out-of-range POST",
                r.status_code == 200 and r.json() == before,
                f"got {r.status_code}")

    too_many = {"profiles": [
        {"ssid": f"test-{i}", "password": "", "priority": i, "enabled": False}
        for i in range(4)
    ]}
    r = post("/api/wifi", json.dumps(too_many))
    c.check("4 wifi profiles rejected", r.status_code == 400,
            f"got {r.status_code}")

    if args.wifi_save:
        profiles = wifi.get("profiles", [])
        payload = [{"ssid": p.get("ssid", ""), "password": "",
                    "priority": p.get("priority", i),
                    "enabled": p.get("enabled", False)}
                   for i, p in enumerate(profiles)]
        if not any(p["ssid"] and p["enabled"] for p in payload):
            c.check("wifi profile available to save", False, str(payload))
        else:
            r = post("/api/wifi", json.dumps({"profiles": payload}), timeout=10)
            c.check("wifi save returned before reconnect", r.status_code == 200,
                    f"got {r.status_code} {r.text[:80]}")
            connected = False
            for _ in range(30):
                try:
                    s = get("/api/status").json()
                    if s.get("wifi_state") == "connected":
                        connected = True
                        break
                except requests.RequestException:
                    pass
                time.sleep(1)
            c.check("wifi reconnected after save", connected)

    if args.negative_ota:
        partition_before = get("/api/status").json().get("running_partition")
        r = post("/api/ota", b"not a firmware image" * 128,
                 content_type="application/octet-stream", timeout=60)
        c.check("non-image OTA rejected", r.status_code == 400,
                f"got {r.status_code}")
        r = get("/api/status")
        c.check("still reachable after rejected OTA", r.status_code == 200,
                f"got {r.status_code}")
        c.check("running partition unchanged after rejected OTA",
                r.json().get("running_partition") == partition_before,
                f"{partition_before} -> {r.json().get('running_partition')}")

        if args.image:
            with open(args.image, "rb") as f:
                image = bytearray(f.read())
            if len(image) < 1024:
                c.check("image large enough", False, f"size {len(image)}")
            else:
                image[-1] ^= 0xFF
                r = post("/api/ota", bytes(image),
                         content_type="application/octet-stream", timeout=120)
                c.check("corrupt image rejected", r.status_code == 400,
                        f"got {r.status_code}")
                r = get("/api/status")
                c.check("still reachable after corrupt image", r.status_code == 200,
                        f"got {r.status_code}")
                c.check("running partition unchanged after corrupt image",
                        r.json().get("running_partition") == partition_before,
                        f"{partition_before} -> {r.json().get('running_partition')}")

    print(f"\n{('PASS' if c.failed == 0 else 'FAIL')}: {c.failed} failure(s)")
    return 0 if c.failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
