import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "utils"))
from modulation_direct import encode_snapshot

TOKEN = bytes.fromhex("00112233445566778899aabbccddeeff")


def decode(data):
    if not 24 <= len(data) <= 512 or data[:4] != b"ML\x02\x00":
        return None
    sequence = int.from_bytes(data[4:8], "little")
    if not sequence:
        return None
    remaining = memoryview(data)[24:]
    known = {}
    while remaining:
        if len(remaining) < 2:
            return None
        tag, length = remaining[:2]
        if len(remaining) < length + 2:
            return None
        if tag in (1, 2, 3):
            if tag in known or length != (3 if tag == 3 else 1):
                return None
            known[tag] = bytes(remaining[2:2 + length])
        elif not tag & 128:
            return None
        remaining = remaining[2 + length:]
    if not known and len(data) != 24:
        return None
    return sequence, data[8:24], known


for line in Path(__file__).with_name("vectors.txt").read_text().splitlines():
    name, mask_text, hex_data = line.split()
    mask = int(mask_text)
    data = bytes.fromhex(hex_data)
    known = {tag: value for tag, value in ((1, b"x"), (2, b"\xa0"), (3, b"\xff\x80\x00"))
             if mask & (1 << (tag - 1))}
    assert decode(data) == ((0x12345678, TOKEN, known) if mask >= 0 else None), name
    if name.startswith("mask_") or name == "full":
        assert len(data) == 24 + sum(2 + len(value) for value in known.values())
        assert encode_snapshot(0x12345678, TOKEN, 120, 160, 255, 128, 0, mask) == data
print("ATAG v2 Python vectors PASS")
