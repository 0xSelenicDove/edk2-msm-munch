#!/usr/bin/env python3
"""Print the notes of the munchpower driver from a Windows crash dump (minidump or MEMORY.DMP).

Usage: python3 munch-power-record.py DUMP...
"""
import mmap
import struct
import sys

SIGNATURE = b"MUNCHPWR"
FIELDS = ("version", "size", "device turned off", "device turned on", "pending action", "image prepared",
          "about to power off", "action then", "decision", "IRQL")
RECORD = struct.Struct("<8s10I")
ACTIONS = {3: "hibernate", 4: "shut down", 5: "restart", 6: "shut down and power off", 0xFFFFFFFF: "not seen"}
DECISIONS = {0: "leave it to Windows", 1: "power off", 2: "restart"}


def find_records(data):
    """Return every distinct, plausible record in the dump."""
    records = []
    position = data.find(SIGNATURE)
    while position != -1:
        if position + RECORD.size <= len(data):
            values = RECORD.unpack(data[position:position + RECORD.size])[1:]
            if values[0] == 1 and values[1] == RECORD.size and values not in records:
                records.append(values)
        position = data.find(SIGNATURE, position + 1)
    return records


def describe(name, value):
    names = ACTIONS if "action" in name else DECISIONS if name == "decision" else {}
    return f"{value} ({names[value]})" if value in names else str(value)


def main(paths):
    if not paths:
        sys.exit(__doc__)
    missing = False
    for path in paths:
        with open(path, "rb") as file, mmap.mmap(file.fileno(), 0, access=mmap.ACCESS_READ) as data:
            records = find_records(data)
        print(f"{path}: {len(records)} record(s)")
        for values in records:
            for name, value in zip(FIELDS, values):
                print(f"  {name}: {describe(name, value)}")
        missing = missing or not records
    return 1 if missing else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
