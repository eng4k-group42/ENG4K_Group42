"""
Runs the frames written by test_bms through the dashboard's own parser and
contract checker, so we know the firmware output is accepted before any
hardware exists.

    python3 check_frames.py frames.txt <path to dashboard/tools>

If the dashboard tools aren't found, it falls back to a basic CRC + JSON check.
"""
import json
import os
import sys
import zlib


def basic_check(line):
    body, _, crc = line.rstrip(b"\n").rpartition(b"*")
    assert len(crc) == 8 and int(crc, 16) == zlib.crc32(body), "CRC mismatch"
    obj = json.loads(body)
    for key in ("v", "seq", "mcu_ms", "state", "pack", "cells"):
        assert key in obj, f"missing {key}"
    assert len(obj["cells"]) == 4
    return obj


def main():
    frames_path = sys.argv[1]
    tools = sys.argv[2] if len(sys.argv) > 2 else ""
    decode = check = None
    if tools and os.path.isdir(tools):
        sys.path.insert(0, os.path.abspath(tools))
        try:
            from serial_frame import decode_frame as decode
            from contract import check_frame as check
            print(f"using dashboard parser from {tools}")
        except Exception as e:  # noqa: BLE001
            print(f"couldn't import dashboard tools ({e}), using basic checks")
    else:
        print("dashboard tools not found, using basic checks")

    ok = 0
    bad = 0
    with open(frames_path, "rb") as f:
        for n, line in enumerate(f, 1):
            try:
                obj = decode(line) if decode else basic_check(line)
                if check:
                    report = check(obj)
                    invalid = {p: st for p, sts in report["fields"].items()
                               for st in sts if st.startswith("invalid")}
                    if invalid or report["unexpected"]:
                        raise ValueError(f"contract: invalid={invalid} unexpected={report['unexpected']}")
                print(f"  frame {n}: OK  state={obj['state']}")
                ok += 1
            except Exception as e:  # noqa: BLE001
                print(f"  frame {n}: REJECTED ({e})")
                bad += 1
    print(f"{ok} frames accepted, {bad} rejected")
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
