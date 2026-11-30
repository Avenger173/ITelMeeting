#!/usr/bin/env python3
"""Wait for the configured local ICE address before starting the VM's SFU."""
import argparse
import ipaddress
import json
from pathlib import Path
import socket
import sys
import time


def wait_for_address(address, timeout):
    deadline = time.monotonic() + timeout
    while True:
        try:
            # An ephemeral socket checks that this IPv4 address is assigned;
            # it neither reserves the media port nor sends any network traffic.
            with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
                probe.bind((address, 0))
            print(f"Local ICE address ready: {address}", flush=True)
            return True
        except OSError:
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                print(f"Waiting for local ICE address timed out: {address}", file=sys.stderr, flush=True)
                return False
            time.sleep(min(1, remaining))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--config", type=Path, default=Path("/etc/smartmeet-livekit/livekit.yaml"))
    parser.add_argument("--timeout", type=float, default=60)
    args = parser.parse_args()
    if not 0 <= args.timeout <= 300:
        parser.error("timeout must be between 0 and 300 seconds")
    try:
        config = json.loads(args.config.read_text())
        address = str(ipaddress.IPv4Address(config["rtc"]["node_ip"]))
        if address == "0.0.0.0":
            raise ValueError("A specific address is required")
    except (OSError, KeyError, ValueError):
        raise SystemExit("Cannot read a valid local rtc.node_ip from the SFU configuration.")
    raise SystemExit(0 if wait_for_address(address, args.timeout) else 1)


if __name__ == "__main__":
    main()
