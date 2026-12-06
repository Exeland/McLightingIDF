#!/usr/bin/env python3
"""Generate and inspect LED-MAP v1 fixtures locally."""

import argparse
import json
import struct
from pathlib import Path


VERSION = 1
MAX_COUNT = 384  # Limit of the firmware accepted for LED-MAP-002-HW.
HEADER = struct.Struct("<HHHH")
MAX_SIZE = HEADER.size + MAX_COUNT * 2 + (MAX_COUNT + 7) // 8


def serpentine(count, assigned):
    if not 1 <= count <= MAX_COUNT or not 0 <= assigned <= count:
        raise ValueError(f"expected 1–{MAX_COUNT} LEDs and 0–count assignments")
    width = min(count, 16)
    height = (count + width - 1) // width
    coords = bytearray(count * 2)
    mask = bytearray((count + 7) // 8)
    for index in range(assigned):
        y, x = divmod(index, width)
        if y % 2:
            x = width - 1 - x
        coords[2 * index:2 * index + 2] = bytes((x, y))
        mask[index // 8] |= 1 << (index % 8)
    return HEADER.pack(VERSION, count, width, height) + coords + mask


def decode(blob):
    if len(blob) < HEADER.size:
        raise ValueError("truncated LED map header")
    version, count, width, height = HEADER.unpack_from(blob)
    if version != VERSION:
        raise ValueError(f"unsupported LED map version {version}")
    if not 1 <= count <= MAX_COUNT or not (1 <= width <= 256 and 1 <= height <= 256):
        raise ValueError("invalid LED count or dimensions")
    mask_offset = HEADER.size + count * 2
    if len(blob) != mask_offset + (count + 7) // 8:
        raise ValueError("blob length does not match LED count")
    mask = blob[mask_offset:]
    if count % 8 and mask[-1] >> (count % 8):
        raise ValueError("nonzero unused bits in the validity mask")

    positions = []
    for index in range(count):
        if not mask[index // 8] & (1 << (index % 8)):
            positions.append(None)
            continue
        offset = HEADER.size + 2 * index
        x, y = blob[offset:offset + 2]
        if x >= width or y >= height:
            raise ValueError(f"LED {index} lies outside the map")
        positions.append((x, y))
    return {
        "version": version,
        "count": count,
        "width": width,
        "height": height,
        "assigned": sum(position is not None for position in positions),
        "position": positions,
    }


def generate(directory, count):
    full = serpentine(count, count)
    different = count + 1 if count < MAX_COUNT else count - 1
    fixtures = {
        "full.bin": full,
        "partial.bin": serpentine(count, count // 2),
        "empty.bin": serpentine(count, 0),
        "incompatible.bin": serpentine(different, different),
        "bad-version.bin": struct.pack("<H", VERSION + 1) + full[2:],
        "truncated.bin": full[:-1],
        "maximum.bin": serpentine(MAX_COUNT, MAX_COUNT),
    }
    directory.mkdir(parents=True, exist_ok=True)
    for name in fixtures:
        if (directory / name).exists():
            raise ValueError(f"fixture already exists: {directory / name}")
    for name, blob in fixtures.items():
        path = directory / name
        with path.open("xb") as file:
            file.write(blob)
        print(f"{path}  {len(blob)} bytes")
    if count == 1:
        print("A one-LED map cannot have a positive incomplete assignment count.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    fixture = commands.add_parser("generate", help="create the hardware test fixtures")
    fixture.add_argument("count", type=int, help="configured LED count")
    fixture.add_argument("directory", type=Path)
    inspect = commands.add_parser("decode", help="print a validated map as JSON")
    inspect.add_argument("blob", type=Path)
    args = parser.parse_args()

    try:
        if args.command == "generate":
            generate(args.directory, args.count)
        else:
            with args.blob.open("rb") as file:
                print(json.dumps(decode(file.read(MAX_SIZE + 1))))
    except (OSError, ValueError) as error:
        parser.error(str(error))


if __name__ == "__main__":
    main()
