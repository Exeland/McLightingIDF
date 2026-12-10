"""Capture timestamped UART diagnostics without sending device commands."""
import argparse
from datetime import datetime
from pathlib import Path
import re
import time

ANSI = re.compile(rb'\x1b\[[0-9;]*m')
SENSITIVE = re.compile(r'password|username|passwd|psk|mqtt://|authorization|token', re.I)
WIFI_NAME = re.compile(r'connected with .*?, aid', re.I)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('port', help='serial port, for example COM10')
    parser.add_argument('output', type=Path, help='log file to create or append')
    parser.add_argument('--baud', type=int, default=115200)
    parser.add_argument('--seconds', type=int, default=60)
    args = parser.parse_args()
    if args.seconds <= 0 or args.baud <= 0:
        parser.error('seconds and baud must be positive')

    import serial

    args.output.parent.mkdir(parents=True, exist_ok=True)
    uart = serial.Serial(port=None, baudrate=args.baud, timeout=0.25)
    uart.port = args.port
    uart.dtr = uart.rts = False
    uart.open()
    deadline = time.monotonic() + args.seconds
    with uart, args.output.open('a', encoding='utf-8', buffering=1) as log:
        while time.monotonic() < deadline:
            raw = ANSI.sub(b'', uart.readline()).decode('utf-8', 'replace').strip()
            if raw and not SENSITIVE.search(raw):
                line = WIFI_NAME.sub('connected, aid', raw)
                stamp = datetime.now().astimezone().isoformat(timespec='milliseconds')
                log.write(f'{stamp} {line}\n')


if __name__ == '__main__':
    main()
