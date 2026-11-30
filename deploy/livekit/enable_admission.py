#!/usr/bin/env python3
"""Migrate the local SFU HTTP API behind Go admission, preserving private keys.

Install the admission-capable Go binary first. No database or ICE settings change.
Config backups stay on Linux; a failed health check restores the original layout.
"""
import argparse
import configparser
import io
import json
import os
from pathlib import Path
import subprocess
import tempfile
import time
import urllib.error
import urllib.request

SFU = Path("/etc/smartmeet-livekit/livekit.yaml")
GO = Path("/opt/smartmeet/golangSignaling/signalserver.ini")
UNITS = ("smartmeet-livekit", "smartmeet-go-signal")


def run(*args):
    subprocess.run(args, check=True, timeout=15, stdout=subprocess.DEVNULL)


def write_private(path, data, stat):
    fd, temporary = tempfile.mkstemp(prefix=".admission-", dir=path.parent)
    try:
        with os.fdopen(fd, "wb") as stream:
            os.fchmod(stream.fileno(), stat.st_mode & 0o777)
            os.fchown(stream.fileno(), stat.st_uid, stat.st_gid)
            stream.write(data)
            stream.flush()
            os.fsync(stream.fileno())
        os.replace(temporary, path)
    finally:
        if os.path.exists(temporary):
            os.unlink(temporary)


def wait_http(port, route="/"):
    for _ in range(20):
        try:
            with urllib.request.urlopen(f"http://127.0.0.1:{port}{route}", timeout=0.5) as response:
                if response.status == 200:
                    return
        except (urllib.error.URLError, TimeoutError):
            pass
        time.sleep(0.25)
    raise RuntimeError(f"HTTP startup check failed on port {port}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args()
    if os.geteuid() != 0:
        raise SystemExit("Run with sudo; private server credentials stay on Linux.")
    originals = {p: (p.read_bytes(), p.stat()) for p in (SFU, GO)}
    sfu = json.loads(originals[SFU][0])
    cfg = configparser.ConfigParser(interpolation=None)
    cfg.read_string(originals[GO][0].decode("utf-8"))
    if not cfg.getboolean("rtc", "enabled", fallback=False):
        raise SystemExit("Configure business RTC token issuance first.")
    if sfu.get("keys", {}).get(cfg["rtc"]["api_key"]) != cfg["rtc"]["api_secret"]:
        raise SystemExit("RTC keys differ; original configuration preserved.")
    if sfu.get("port") not in (7880, 7885):
        raise SystemExit("Unexpected original SFU port; configuration preserved.")
    if cfg["rtc"]["url"] != f"ws://{sfu['rtc']['node_ip']}:7880":
        raise SystemExit("This migration requires the local VM SDK URL on port 7880.")
    if args.check:
        print("Admission migration preflight passed; private keys match and public URL stays on 7880.")
        return
    # Keep the first backup, including the original ownership and permissions.
    for path, (data, stat) in originals.items():
        backup = path.with_name(path.name + ".before-admission")
        if not backup.exists():
            write_private(backup, data, stat)
    sfu["port"], sfu["bind_addresses"] = 7885, ["127.0.0.1"]
    cfg["rtc"].update(admission_enabled="true", admission_listen="0.0.0.0:7880",
                      upstream_url="http://127.0.0.1:7885")
    output = io.StringIO()
    cfg.write(output)
    try:
        # Stop Go before moving the SFU, so no new tokens are issued mid-switch.
        run("systemctl", "stop", UNITS[1])
        run("systemctl", "stop", UNITS[0])
        write_private(SFU, (json.dumps(sfu, indent=2)+"\n").encode(), originals[SFU][1])
        write_private(GO, output.getvalue().encode(), originals[GO][1])
        run("systemctl", "start", UNITS[0])
        wait_http(7885)
        run("systemctl", "start", UNITS[1])
        wait_http(cfg.getint("server", "listen_port"), "/healthz")
        wait_http(7880, "/healthz")
        for route, status in (("/rtc", 401), ("/twirp/livekit.RoomService/ListRooms", 404)):
            try:
                urllib.request.urlopen("http://127.0.0.1:7880"+route, timeout=2).close()
            except urllib.error.HTTPError as error:
                if error.code == status:
                    continue
            raise RuntimeError("Public RTC entry did not enforce the route/credential check")
        sockets = subprocess.check_output(["ss", "-H", "-lnt", "sport", "=", ":7885"], text=True).splitlines()
        if not sockets or any(line.split()[3] != "127.0.0.1:7885" for line in sockets):
            raise RuntimeError("Internal SFU HTTP listener is not loopback-only")
    except Exception:
        run("systemctl", "stop", *UNITS)
        for path, (data, stat) in originals.items():
            write_private(path, data, stat)
        run("systemctl", "start", *UNITS)
        raise
    print("RTC admission ready: public 7880 -> Go -> loopback 7885; business 9001 and ICE 7881/7882 preserved.")
    print("Private keys, database settings, and original config backups remain on Linux.")


if __name__ == "__main__":
    main()
