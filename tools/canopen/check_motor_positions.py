#!/usr/bin/env python3
"""Poll /motor_get on the CAN master and count wrong axis positions. Moves nothing.

Park all axes at four DIFFERENT positions first and leave them at rest. The most
frequent value of each axis is taken as the truth; every other value is an error.

    python check_motor_positions.py --port /dev/ttyUSB0 [--minutes 5] [--hz 10]
    python check_motor_positions.py --selftest
"""
import argparse
import json
import sys
import time
from collections import Counter


def find_errors(samples):
    """samples: [(ms within the second, {axis: position})] -> (truth, errors)"""
    axes = sorted({a for _, pos in samples for a in pos})
    truth = {a: Counter(pos[a] for _, pos in samples if a in pos).most_common(1)[0][0] for a in axes}
    errors = []
    for ms, pos in samples:
        for a, p in pos.items():
            if p != truth[a]:
                errors.append((ms, a, p, [b for b in axes if b != a and truth[b] == p]))
    return truth, errors


def poll(port, baud, minutes, hz):
    import serial
    samples, missed, qid = [], 0, 1000
    with serial.Serial(port, baud, timeout=0.1) as ser:
        time.sleep(3)  # opening the port may reset the master
        ser.reset_input_buffer()
        end = time.time() + minutes * 60
        while time.time() < end:
            start = time.time()
            qid += 1
            ser.write((json.dumps({"task": "/motor_get", "position": True, "qid": qid}) + "\n").encode())
            while time.time() - start < 1.0:
                try:
                    msg = json.loads(ser.readline())
                except ValueError:
                    continue
                if isinstance(msg, dict) and msg.get("qid") == qid and "motor" in msg:
                    samples.append((int(time.time() * 1000) % 1000,
                                    {s["stepperid"]: s["position"] for s in msg["motor"]["steppers"]}))
                    break
            else:
                missed += 1
            time.sleep(max(0.0, 1 / hz - (time.time() - start)))
    return samples, missed


def selftest():
    good = {0: 99175, 1: 0, 2: 210890, 3: 5}
    truth, errors = find_errors([(1, good)] * 5 + [(346, {**good, 2: 99175})])
    assert truth == good
    assert errors == [(346, 2, 99175, [0])]
    print("selftest ok")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port")
    ap.add_argument("--baud", type=int, default=921600)
    ap.add_argument("--minutes", type=float, default=5)
    ap.add_argument("--hz", type=float, default=10)
    ap.add_argument("--selftest", action="store_true")
    args = ap.parse_args()
    if args.selftest:
        return selftest()
    if not args.port:
        ap.error("--port is required")

    samples, missed = poll(args.port, args.baud, args.minutes, args.hz)
    if not samples:
        sys.exit("no /motor_get reply received")
    truth, errors = find_errors(samples)
    if len(set(truth.values())) < len(truth):
        sys.exit(f"two axes are parked at the same position, the check cannot tell them apart: {truth}")
    for ms, axis, pos, like in errors:
        print(f"at {ms:3d} ms: axis {axis} reported {pos}" + (f" = position of axis {like[0]}" if like else ""))
    print(f"{len(samples)} replies, {missed} missing, {len(errors)} wrong values, truth {truth}")
    sys.exit(1 if errors else 0)


if __name__ == "__main__":
    main()
