#!/usr/bin/env python3
"""Run one sequential 1,000-SELECT check using an existing device session."""

import argparse
import http.client
import ipaddress
import json
import math
import socket
import statistics
import time

from hw_map import MAX_COUNT


SELECTS = 1000
SNAPSHOT = "/ledidentify.json"
PREFIX = "/ledidentify"


def exchange(connection, method, path):
    started = time.perf_counter()
    connection.request(method, path, body=b"" if method == "POST" else None)
    with connection.getresponse() as response:
        body = response.read(4097)
        try:
            data = json.loads(body) if len(body) <= 4096 else None
        except (UnicodeError, ValueError):
            data = None
        elapsed_ms = (time.perf_counter() - started) * 1000
        return response.status, data if isinstance(data, dict) else None, elapsed_ms


def snapshot(connection):
    status, data, _ = exchange(connection, "GET", SNAPSHOT)
    if status != 200 or data is None:
        raise ValueError(f"{SNAPSHOT} returned HTTP {status} or invalid JSON")
    return data


def accepted(status, reply):
    return (
        status == 200 and reply is not None and reply.get("result") == "ok"
        and type(reply.get("command_id")) is int and reply["command_id"] > 0
    )


def late_result(connection, command_id):
    deadline = time.monotonic() + 8
    while True:
        state = snapshot(connection)
        if not state.get("pending") or state.get("pending_id") != command_id:
            return state
        if time.monotonic() >= deadline:
            return state
        time.sleep(0.25)


def run(connection, brightness):
    summary = {"requested": SELECTS, "attempted": 0, "successes": 0, "errors": 0, "timeouts": 0}
    timings = []
    started = False
    last_command_id = None
    try:
        before = snapshot(connection)
        summary["before"] = before
        count = before.get("device_count")
        if before.get("state") != "normal" or before.get("pending") is not False:
            raise ValueError("Animator must be idle and in normal state before the run")
        if type(count) is not int or not 1 <= count <= MAX_COUNT:
            raise ValueError("Animator reported no usable physical LED count")

        status, reply, _ = exchange(connection, "POST", PREFIX + "/start")
        summary["start"] = {"status": status, "reply": reply}
        last_command_id = reply.get("command_id") if reply else None
        if status == 504 and reply and reply.get("command_id"):
            state = late_result(connection, last_command_id)
            summary["late_start"] = state
            started = state.get("last_id") == last_command_id and state.get("last_result") == "ok"
        if not accepted(status, reply):
            raise ValueError("START was not confirmed; no SELECT commands sent")
        started = True

        for i in range(SELECTS):
            index = i % count
            summary["last_attempted_index"] = index
            summary["attempted"] += 1
            status, reply, elapsed_ms = exchange(
                connection, "POST", f"{PREFIX}/select?index={index}&brightness={brightness}"
            )
            timings.append(elapsed_ms)
            if reply and reply.get("command_id"):
                last_command_id = reply["command_id"]
            if not accepted(status, reply):
                summary["failure"] = {"index": index, "status": status, "reply": reply}
                if status == 504:
                    summary["timeouts"] += 1
                    if reply and reply.get("command_id"):
                        summary["late_select"] = late_result(connection, reply["command_id"])
                else:
                    summary["errors"] += 1
                break
            summary["successes"] += 1
    except (TimeoutError, socket.timeout) as error:
        summary["timeouts"] += 1
        summary["problem"] = str(error)
    except (OSError, ValueError, http.client.HTTPException) as error:
        summary["errors"] += 1
        summary["problem"] = str(error)
    finally:
        if started:
            try:
                # Check the live slot before the only cleanup command.
                current = snapshot(connection)
                summary["before_stop"] = current
                if (current.get("pending") is False and current.get("last_id") == last_command_id
                        and current.get("state") in {"blackout", "selected"}):
                    status, reply, _ = exchange(connection, "POST", PREFIX + "/stop")
                    summary["stop"] = {"status": status, "reply": reply}
                    if status == 504 and reply and reply.get("command_id"):
                        summary["after"] = late_result(connection, reply["command_id"])
                    else:
                        summary["after"] = snapshot(connection)
            except (OSError, ValueError, http.client.HTTPException) as error:
                summary["cleanup_problem"] = str(error)
        if timings:
            ordered = sorted(timings)
            summary["response_ms"] = {
                "count": len(ordered),
                "min": round(ordered[0], 3),
                "mean": round(statistics.mean(ordered), 3),
                "p95": round(ordered[math.ceil(0.95 * len(ordered)) - 1], 3),
                "max": round(ordered[-1], 3),
            }
    return summary


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("address", type=ipaddress.IPv4Address)
    parser.add_argument("--brightness", type=int, default=64)
    args = parser.parse_args()
    if not 1 <= args.brightness <= 64:
        parser.error("--brightness must be between 1 and 64")
    connection = http.client.HTTPConnection(str(args.address), timeout=6)
    try:
        summary = run(connection, args.brightness)
    finally:
        connection.close()
    print(json.dumps(summary, indent=2))
    after = summary.get("after", {})
    stop = summary.get("stop", {})
    return 0 if (summary["successes"] == SELECTS and accepted(stop.get("status"), stop.get("reply"))
                 and after.get("state") == "normal" and
                 after.get("pending") is False and after.get("output_valid") is True) else 1


if __name__ == "__main__":
    raise SystemExit(main())
