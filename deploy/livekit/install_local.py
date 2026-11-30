#!/usr/bin/env python3
"""Install the pinned SFU for Windows-to-Ubuntu VM prototype tests."""

import argparse
import grp
import hashlib
import ipaddress
import json
import os
from pathlib import Path
import pwd
import secrets
import shutil
import subprocess
import tarfile
import time
import urllib.error
import urllib.request


BUNDLE = Path(__file__).resolve().parent
APP = Path("/opt/smartmeet/livekit")
CONFIG_DIR = Path("/etc/smartmeet-livekit")
CONFIG = CONFIG_DIR / "livekit.yaml"
UNIT = "smartmeet-livekit.service"
ACCOUNT = "smartmeet-livekit"


def run(*args, **kwargs):
    return subprocess.run(args, check=True, **kwargs)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--node-ip", required=True)
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args()
    address = ipaddress.IPv4Address(args.node_ip)
    if not address.is_private or address.is_loopback or address.is_link_local:
        raise RuntimeError("This installer requires the VM's private LAN address.")
    addresses = subprocess.check_output(["hostname", "-I"], text=True).split()
    if str(address) not in addresses:
        raise RuntimeError("The advertised node IP is not assigned to this VM.")
    versions = json.loads((BUNDLE / "versions.json").read_text())
    version = versions["server"]["version"]
    archive_path = BUNDLE / f"livekit_{version}_linux_amd64.tar.gz"
    if hashlib.sha256(archive_path.read_bytes()).hexdigest() != versions["server"]["sha256"]:
        raise RuntimeError("Server release checksum mismatch.")
    for filename in (UNIT, "wait_for_address.py"):
        if not (BUNDLE / filename).is_file():
            raise RuntimeError(f"Missing SFU deployment file: {filename}")
    if args.check:
        print(f"SFU preflight passed: {version}, checksum and node IP {address}.")
        return
    if os.geteuid() != 0:
        raise RuntimeError("Installation requires sudo.")
    os.umask(0o027)
    try:
        grp.getgrnam(ACCOUNT)
    except KeyError:
        run("groupadd", "--system", ACCOUNT)
    gid = grp.getgrnam(ACCOUNT).gr_gid
    try:
        account = pwd.getpwnam(ACCOUNT)
    except KeyError:
        run("useradd", "--system", "--gid", ACCOUNT, "--no-create-home",
            "--home-dir", "/nonexistent", "--shell", "/usr/sbin/nologin", ACCOUNT)
        account = pwd.getpwnam(ACCOUNT)
    if account.pw_uid == 0 or account.pw_gid != gid:
        raise RuntimeError("Unexpected service account.")
    APP.mkdir(parents=True, exist_ok=True)
    os.chown(APP, 0, gid)
    os.chmod(APP, 0o750)
    shutil.copyfile(BUNDLE / "wait_for_address.py", APP / "wait_for_address.py")
    os.chown(APP / "wait_for_address.py", 0, gid)
    os.chmod(APP / "wait_for_address.py", 0o640)
    with tarfile.open(archive_path, "r:gz") as archive:
        for name in ("livekit-server", "LICENSE"):
            member = archive.getmember(name)
            if not member.isfile():
                raise RuntimeError("Unexpected server archive entry.")
            staged = APP / (name + ".new")
            staged.write_bytes(archive.extractfile(member).read())
            os.chmod(staged, 0o755 if name == "livekit-server" else 0o644)
            os.replace(staged, APP / name)
    CONFIG_DIR.mkdir(exist_ok=True)
    os.chown(CONFIG_DIR, 0, gid)
    os.chmod(CONFIG_DIR, 0o750)
    if CONFIG.exists():
        config = json.loads(CONFIG.read_text())
        if config.get("port") not in (7880, 7885) or config.get("rtc", {}).get("node_ip") != str(address):
            raise RuntimeError("Existing SFU configuration differs; preserved for review.")
        if config["port"] == 7885 and config.get("bind_addresses") != ["127.0.0.1"]:
            raise RuntimeError("The internal SFU API must bind only to loopback.")
        if not config.get("keys") or any(len(secret) < 32 for secret in config["keys"].values()):
            raise RuntimeError("Existing SFU credentials need review.")
    else:
        config = {
            "port": 7885,
            "bind_addresses": ["127.0.0.1"],
            "rtc": {"node_ip": str(address), "use_external_ip": False,
                    "tcp_port": 7881, "udp_port": 7882},
            "keys": {"local_" + secrets.token_hex(8): secrets.token_hex(32)},
            "logging": {"level": "warn"},
            "room": {"empty_timeout": 30, "departure_timeout": 5},
        }
        # JSON is a YAML subset and also lets the local token helper parse it
        # using only Python's standard library. Never print this configuration.
        with CONFIG.open("x", encoding="utf-8") as output:
            json.dump(config, output, indent=2)
            output.write("\n")
    os.chown(CONFIG, 0, gid)
    os.chmod(CONFIG, 0o640)
    unit_path = Path("/etc/systemd/system") / UNIT
    shutil.copyfile(BUNDLE / UNIT, unit_path)
    os.chmod(unit_path, 0o644)
    run("systemd-analyze", "verify", str(unit_path))
    run("systemctl", "daemon-reload")
    run("systemctl", "enable", UNIT)
    run("systemctl", "restart", UNIT)
    for _ in range(20):
        try:
            with urllib.request.urlopen(f"http://127.0.0.1:{config['port']}/", timeout=1) as response:
                if response.status == 200:
                    break
        except (urllib.error.URLError, TimeoutError):
            pass
        time.sleep(1)
    else:
        raise RuntimeError("SFU startup failed; inspect smartmeet-livekit.service logs.")
    print(f"LiveKit {version} HTTP port {config['port']} ready; ICE TCP 7881 / UDP 7882.")
    print("The public SDK entry is Go admission on port 7880; run configure_signaling.py next.")
    print("Private server keys are stored only in /etc/smartmeet-livekit/livekit.yaml.")
    run("systemctl", "is-active", UNIT)


if __name__ == "__main__":
    main()
