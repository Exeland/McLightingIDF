"""Exercise Direct UDP using one or more HTTP-authorized controllers."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import getpass
import json
import random
import secrets
import socket
import struct
import time
from urllib.parse import quote, urlsplit

from modulation_udp import http


def encode_snapshot(sequence, token, speed, brightness, r, g, b, mask=7):
    if not 0 <= mask <= 7 or len(token) != 16 or not 1 <= sequence <= 0xFFFFFFFF:
        raise ValueError("Invalid ATAG header or mask")
    packet = bytearray(struct.pack("<2sBBI16s", b"ML", 2, 0, sequence, token))
    if mask & 1:
        packet.extend((1, 1, speed))
    if mask & 2:
        packet.extend((2, 1, brightness))
    if mask & 4:
        packet.extend((3, 3, r, g, b))
    return bytes(packet)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("controllers", nargs="+", help="controller base URLs")
    parser.add_argument("--broadcast", metavar="IP", help="send once to this IPv4 broadcast address")
    parser.add_argument("--login", action="store_true")
    parser.add_argument("--mask", type=lambda value: int(value, 0), choices=range(1, 8), default=7,
                        help="active channels: Speed=1, Brightness=2, RGB=4")
    parser.add_argument("--hz", type=int, choices=(10, 25, 50), default=25)
    parser.add_argument("--seconds", type=float, default=10)
    parser.add_argument("--seed", type=int, default=42)
    for name in ("loss", "duplicate", "reorder"):
        parser.add_argument("--" + name, type=float, default=0)
    args = parser.parse_args()
    if not 0 < args.seconds <= 240 or any(
        not 0 <= p <= 1 for p in (args.loss, args.duplicate, args.reorder)
    ):
        parser.error("seconds must be in (0, 240] and probabilities in [0, 1]")
    bases = [url.rstrip("/") for url in args.controllers]
    hosts = [urlsplit(url).hostname for url in bases]
    if not all(hosts) or len(set(bases)) != len(bases):
        parser.error("provide distinct complete controller URLs")
    password = getpass.getpass() if args.login else None
    if password is not None:
        for base in bases:
            http(base, "/run?cmd=" + quote("pswd " + password, safe=""), b"")

    request = dict(realtime=True, transport="direct", mask=args.mask)
    if len(bases) > 1 or args.broadcast:
        request.update(stream=secrets.randbelow(2147483647) + 1, token=secrets.token_hex(16))
    joined = {}
    rng = random.Random(args.seed)
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
        if args.broadcast:
            sock.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)

        try:
            # Join in parallel so setup time consumes as little of the 500 ms watchdog as possible.
            with ThreadPoolExecutor(max_workers=len(bases)) as pool:
                results = {base: pool.submit(http, base, "/control.json", request) for base in bases}
                failures = []
                for base, result in results.items():
                    try:
                        joined[base] = json.loads(result.result())
                    except (OSError, ValueError) as error:
                        failures.append(error)
            if failures:
                raise failures[0]
            first = joined[bases[0]]
            token = request["token"] if "token" in request else first["token"]
            if first["version"] != 2:
                raise ValueError("Controller does not support ATAG v2")
            if any(item.get("mask") != args.mask for item in joined.values()):
                raise ValueError("Controllers did not confirm the requested mask")
            token_bytes = bytes.fromhex(token)
            if any((item["version"], item["stream"], item["port"]) !=
                   (first["version"], first["stream"], first["port"]) for item in joined.values()):
                raise ValueError("Controllers returned different stream parameters")
            targets = [(host, first["port"]) for host in ([args.broadcast] if args.broadcast else hosts)]

            def send(packet):
                for target in targets:
                    sock.sendto(packet, target)
                    if rng.random() < args.duplicate:
                        sock.sendto(packet, target)

            started = time.monotonic()
            held = None
            for index in range(int(args.seconds * args.hz)):
                time.sleep(max(0, started + index / args.hz - time.monotonic()))
                packet = encode_snapshot(index + 1, token_bytes, 80 + index % 120, 128,
                                         index % 256, 64, 255 - index % 256, mask=args.mask)
                if rng.random() < args.loss:
                    continue
                if held is None and rng.random() < args.reorder:
                    held = packet
                    continue
                send(packet)
                if held is not None:
                    send(held)
                    held = None
            if held is not None:
                send(held)
            with ThreadPoolExecutor(max_workers=len(bases)) as pool:
                diagnostics = pool.map(lambda base: json.loads(http(base, "/control.json"))["udp"], bases)
                for base, counters in zip(bases, diagnostics):
                    print(base, counters)
        finally:
            with ThreadPoolExecutor() as pool:
                closes = {base: pool.submit(http, base, "/control.json",
                                           dict(realtime=False, session=item["session"]))
                          for base, item in joined.items()}
                for base, result in closes.items():
                    try:
                        result.result()
                    except OSError as error:
                        print(base, "close:", error)


if __name__ == "__main__":
    main()
