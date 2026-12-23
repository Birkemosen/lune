#!/usr/bin/env python3
"""Source check: Lv6ValveController's public accessors guard a missing mutex.

Other components (template sensors, the dashboard's HTTP handlers) may call
them before the controller's setup() has created telemetry_mutex_, or after
setup() failed. xSemaphoreTake() on a null handle asserts: build 345 panicked
on boot when the Motor Fault template sensor's setup() called
any_zone_faulted() (1. sal 2026-12-24). The controller needs ESP-IDF and
FreeRTOS, so it cannot be built on the host; this checks the source instead.

Rule: every public (no trailing underscore) const accessor that takes
telemetry_mutex_ checks `telemetry_mutex_ == nullptr` before its first take.
Read paths are what template sensors and the dashboard poll from boot on. The
public commands (reset_fault, request_back_off, set_position_hint,
reset_learned_factors) predate this check and only run on a user action.
"""
import re
import sys
from pathlib import Path

SRC = Path(__file__).resolve().parents[2] / "components/lv6_valve_controller/lv6_valve_controller.cpp"
TAKE = "xSemaphoreTake(telemetry_mutex_"
DEF = re.compile(r"\n[A-Za-z_][\w:<>\s\*&]*?\bLv6ValveController::(\w+)\(([^)]*)\)\s*(const\s*)?\{")


def bodies(text):
    for m in DEF.finditer(text):
        i, depth = m.end(), 1
        while depth:
            depth += {"{": 1, "}": -1}.get(text[i], 0)
            i += 1
        yield m.group(1), bool(m.group(3)), text[m.end():i]


def main():
    text = SRC.read_text()
    checked, bad = [], []
    for name, is_const, body in bodies(text):
        if name.endswith("_") or not is_const or TAKE not in body:
            continue
        before = body[: body.index(TAKE)]
        checked.append(name)
        if "telemetry_mutex_ == nullptr" not in before:
            bad.append(name)
    for must in ("any_zone_faulted", "get_fault_evidence", "get_telemetry", "get_position"):
        if must not in checked:
            print(f"FAIL  {must} not found taking telemetry_mutex_ (check out of date?)")
            return 1
    for name in bad:
        print(f"FAIL  Lv6ValveController::{name} takes telemetry_mutex_ without a nullptr guard")
    if bad:
        return 1
    print(f"mutex guards: {len(checked)} public accessors guard a missing telemetry_mutex_")
    return 0


if __name__ == "__main__":
    sys.exit(main())
