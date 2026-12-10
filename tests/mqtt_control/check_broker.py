#!/usr/bin/env python3
"""Hardware smoke test for the McLighting Custom MQTT profile (Paho 2.x)."""

import argparse
import getpass
import json
import math
import os
from pathlib import Path
import sys
import time


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("host", nargs="?", help="MQTT broker address")
    parser.add_argument("--config", type=Path, help="read connection settings from a JSON file")
    parser.add_argument("--port", type=int)
    parser.add_argument("--topic", help="device base topic")
    parser.add_argument("--username")
    parser.add_argument("--timeout", type=float)
    parser.add_argument("--set-brightness", type=int, choices=range(101), metavar="0..100",
                        help="change the device brightness and then restore it")
    args = parser.parse_args()
    config = {}
    if args.config is not None:
        try:
            config = json.loads(args.config.read_text(encoding="utf-8-sig"))
        except (OSError, ValueError):
            parser.error("cannot read config as UTF-8 JSON")
        allowed = {"host", "port", "topic", "username", "password", "timeout"}
        if not isinstance(config, dict) or config.keys() - allowed:
            parser.error("config must be an object with supported connection fields")

    for key, default in (("host", None), ("port", 1883), ("topic", "mclighting/test"),
                         ("username", None), ("timeout", 10)):
        if getattr(args, key) is None:
            setattr(args, key, config.get(key, default))
    if not isinstance(args.host, str) or not args.host.strip():
        parser.error("provide a broker host in the config or on the command line")
    if (type(args.port) is not int or not 1 <= args.port <= 65535
            or type(args.timeout) not in (int, float)
            or not math.isfinite(args.timeout) or args.timeout <= 0):
        parser.error("port must be 1..65535 and timeout must be positive")
    base = args.topic
    if not isinstance(base, str) or not base or any(char in base for char in "+#\0"):
        parser.error("topic must be a non-empty base topic without wildcards")
    password = config.get("password")
    if args.username is not None and not isinstance(args.username, str):
        parser.error("username must be a string or null")
    if password is not None and (not isinstance(password, str) or args.username is None):
        parser.error("password must be a string with a username, or null")

    try:
        import paho.mqtt.client as mqtt
    except ImportError:
        parser.exit(2, 'Install the dependency: python -m pip install "paho-mqtt>=2,<3"\n')

    client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, protocol=mqtt.MQTTv311)
    client.suppress_exceptions = False
    if args.username is not None:
        password = os.environ.get("MQTT_TEST_PASSWORD", password)
        if password is None:
            password = getpass.getpass("MQTT password: ")
        client.username_pw_set(args.username, password)

    messages = []
    connection = []
    subscriptions = []
    state_topic = f"{base}/state"
    availability_topic = f"{base}/availability"

    def on_connect(client, userdata, flags, reason, properties):
        connection.append(reason)
        if not reason.is_failure:
            result, _ = client.subscribe([(state_topic, 0), (availability_topic, 0)])
            if result != mqtt.MQTT_ERR_SUCCESS:
                raise RuntimeError(f"SUBSCRIBE failed: {result}")

    client.on_connect = on_connect
    client.on_subscribe = lambda c, u, mid, reasons, p: subscriptions.extend(reasons)
    client.on_message = lambda c, u, msg: messages.append(msg)

    def wait_for(read, description):
        deadline = time.monotonic() + args.timeout
        while True:
            value = read()
            if value is not None:
                return value
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                raise RuntimeError(f"timeout waiting for {description}")
            result = client.loop(timeout=min(remaining, 0.25))
            if result != mqtt.MQTT_ERR_SUCCESS:
                raise RuntimeError(f"MQTT connection: {mqtt.error_string(result)}")

    def receive(topic, retained, since=0, predicate=lambda payload: True):
        return wait_for(
            lambda: next((msg.payload for msg in messages[since:]
                          if msg.topic == topic and msg.retain == retained
                          and predicate(msg.payload)), None),
            f"{'retained' if retained else 'live'} {topic}",
        )

    def publish(path, payload):
        result = client.publish(f"{base}/{path}", payload, qos=0, retain=False)
        if result.rc != mqtt.MQTT_ERR_SUCCESS:
            raise RuntimeError(f"PUBLISH /{path}: {mqtt.error_string(result.rc)}")

    def brightness(payload):
        value = json.loads(payload)["brightness"]
        if type(value) is not int or not 0 <= value <= 100:
            raise ValueError("state has invalid brightness")
        return value

    def set_brightness(value):
        since = len(messages)
        publish("set", json.dumps({"brightness": value}))
        receive(state_topic, False, since, lambda payload: brightness(payload) == value)

    try:
        client.connect(args.host, args.port, keepalive=30)
        reason = wait_for(lambda: connection[0] if connection else None, "CONNACK")
        if reason.is_failure:
            raise RuntimeError(f"broker rejected connection: {reason}")
        reasons = wait_for(lambda: subscriptions or None, "SUBACK")
        if len(reasons) != 2 or any(reason.is_failure for reason in reasons):
            raise RuntimeError(f"broker rejected subscriptions: {reasons}")
        status = receive(availability_topic, True)
        if status != b"online":
            raise RuntimeError(f"device is not online: {status!r}")
        brightness(receive(state_topic, True))
        print("PASS retained availability and state", flush=True)

        since = len(messages)
        publish("get", b"")
        state = receive(state_topic, False, since)
        original = brightness(state)
        print("PASS empty /get:", state.decode(), flush=True)

        if args.set_brightness is not None:
            if args.set_brightness == original:
                raise RuntimeError("choose a test brightness different from the current value")
            try:
                set_brightness(args.set_brightness)
                print("PASS /set brightness", flush=True)
            finally:
                try:
                    set_brightness(original)
                    print(f"PASS restored brightness to {original}", flush=True)
                except (OSError, RuntimeError, ValueError, KeyError) as error:
                    raise RuntimeError(
                        f"could not confirm restoration to {original}: {error}"
                    ) from error
    except (OSError, RuntimeError, ValueError, KeyError) as error:
        print(f"FAIL: {error}", file=sys.stderr)
        return 1
    finally:
        client.disconnect()
    return 0


if __name__ == "__main__":
    sys.exit(main())
