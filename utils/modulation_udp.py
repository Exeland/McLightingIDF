"""Exercise MODULATION-004A using the controller's existing HTTP authorization."""
import argparse
import getpass
import json
import random
import socket
import time
from urllib.parse import quote, urlsplit
from urllib.request import Request, urlopen


def http(base, path, body=None):
    if isinstance(body, dict):
        body = json.dumps(body).encode()
    request = Request(base + path, data=body)
    if body:
        request.add_header("Content-Type", "application/json")
    with urlopen(request, timeout=2) as response:
        return response.read()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("url", help="controller base URL, e.g. http://192.168.4.1")
    parser.add_argument("--hz", type=int, choices=(10, 25, 50), required=True)
    parser.add_argument("--seconds", type=float, default=10)
    parser.add_argument("--speed", type=int, default=120, choices=range(256), metavar="0..255")
    for option in ("loss", "duplicate", "reorder"):
        parser.add_argument("--" + option, type=float, default=0, metavar="PROBABILITY")
    parser.add_argument("--seed", type=int, default=42)
    parser.add_argument("--login", action="store_true", help="prompt for the WEB password")
    args = parser.parse_args()
    if not (0 < args.seconds <= 240) or any(
        not 0 <= p <= 1 for p in (args.loss, args.duplicate, args.reorder)
    ):
        parser.error("seconds must be in (0, 240] and probabilities in [0, 1]")
    base = args.url.rstrip("/")
    host = urlsplit(base).hostname
    if not host:
        parser.error("provide a complete controller URL")
    if args.login:
        http(base, "/run?cmd=" + quote("pswd " + getpass.getpass(), safe=""), b"")
    before = json.loads(http(base, "/control.json"))["udp"]
    rng = random.Random(args.seed)
    counts = dict(sent=0, lost=0, duplicated=0, reordered=0)
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
        session = json.loads(http(base, "/control.json", {"realtime": True, "transport": "udp"}))
        address = (host, session["port"])
        identity = {key: session[key] for key in ("version", "token", "session")}

        def send(packet):
            sock.sendto(packet, address)
            counts["sent"] += 1
            if rng.random() < args.duplicate:
                sock.sendto(packet, address)
                counts["duplicated"] += 1

        held = None
        try:
            http(base, "/control.json", {"realtime": True, "session": session["session"],
                                         "sequence": 1, "speed": args.speed})
            started = time.monotonic()
            for index in range(int(args.seconds * args.hz)):
                time.sleep(max(0, started + index / args.hz - time.monotonic()))
                body = dict(identity, sequence=index + 2)
                if index % args.hz == 0:
                    body["keepalive"] = True
                else:
                    body["mod"] = dict(op="upsert", slot=0, target="speed", mix="add",
                                       type="pulse", **{"from": 0}, peak=70, attack_ms=30,
                                       hold_ms=0, release_ms=120, restart=True)
                packet = json.dumps(body, separators=(",", ":")).encode()
                if rng.random() < args.loss:
                    counts["lost"] += 1
                    continue
                if held is None and rng.random() < args.reorder:
                    held = packet
                    continue
                send(packet)
                if held is not None:
                    send(held)
                    counts["reordered"] += 1
                    held = None
            if held is not None:
                send(held)
        finally:
            after = {}
            try:
                after = json.loads(http(base, "/control.json"))["udp"]
            finally:
                try:
                    http(base, "/control.json", {"realtime": False, "session": session["session"]})
                except OSError as error:
                    print("Close:", error)
            print("Sender:", counts)
            print("Counters:", {k: (v - before[k]) & 0xFFFFFFFF for k, v in after.items()
                                if type(v) is int and k not in ("port", "version", "sequence")})
            print("Session:", {k: after.get(k) for k in ("active", "sequence")})


if __name__ == "__main__":
    main()
