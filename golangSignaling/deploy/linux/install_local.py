#!/usr/bin/env python3
"""Install a prebuilt signal server and MySQL on a local Ubuntu 22.04 VM."""

import argparse
import configparser
import grp
import hashlib
import os
from pathlib import Path
import platform
import pwd
import re
import secrets
import shutil
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request


BUNDLE = Path(__file__).resolve().parent
APP_DIR = Path("/opt/smartmeet/golangSignaling")
CONFIG = APP_DIR / "signalserver.ini"
UNIT = "smartmeet-go-signal.service"
MARKER = "smartmeet-local-v1"


def run(*args, **kwargs):
    return subprocess.run(args, check=True, **kwargs)


def preflight():
    release = Path("/etc/os-release").read_text()
    if 'ID=ubuntu' not in release or 'VERSION_ID="22.04"' not in release:
        raise RuntimeError("This local installer targets Ubuntu 22.04 only.")
    if platform.machine() != "x86_64":
        raise RuntimeError("The supplied binary requires x86_64.")
    expected_files = {"signalserver", "install_local.py", UNIT}
    entries = {}
    for line in (BUNDLE / "SHA256SUMS").read_text().splitlines():
        digest, name = line.split("  ", 1)
        if name not in expected_files or name in entries:
            raise RuntimeError("Unexpected checksum manifest entry.")
        entries[name] = digest
    if entries.keys() != expected_files:
        raise RuntimeError("The deployment bundle is incomplete.")
    for name, digest in entries.items():
        if hashlib.sha256((BUNDLE / name).read_bytes()).hexdigest() != digest:
            raise RuntimeError(f"Checksum mismatch: {name}")
    with (BUNDLE / "signalserver").open("rb") as binary:
        header = binary.read(20)
    if header[:6] != b"\x7fELF\x02\x01" or header[18:20] != b"\x3e\x00":
        raise RuntimeError("Expected a Linux amd64 ELF binary.")


def root_mysql(sql):
    result = run("mysql", "--protocol=socket", "--user=root", "--batch",
                 "--skip-column-names", input=sql, text=True, capture_output=True)
    return result.stdout.strip()


def configure_database(service_gid):
    cfg = configparser.ConfigParser(interpolation=None)
    if CONFIG.exists():
        cfg.read(CONFIG)
        expected = {
            "deployment": {"managed_by": MARKER},
            "server": {"listen_host": "0.0.0.0", "listen_port": "9001"},
            "database": {"driver": "QMYSQL", "database_name": "smartmeet",
                         "host": "127.0.0.1", "port": "3306", "user": "smartmeet"},
        }
        for section, values in expected.items():
            for name, value in values.items():
                if cfg.get(section, name, fallback=None) != value:
                    raise RuntimeError("Existing server configuration differs; preserved for review.")
        password = cfg.get("database", "password", fallback="")
        if not re.fullmatch(r"[0-9a-f]{48}", password):
            raise RuntimeError("Existing managed password has an unexpected format.")
    else:
        existing = root_mysql("SELECT COUNT(*) FROM mysql.user WHERE User='smartmeet';")
        if existing != "0":
            raise RuntimeError("An existing MySQL smartmeet account needs manual configuration; preserved.")
        password = secrets.token_hex(24)
        cfg["server"] = {"listen_host": "0.0.0.0", "listen_port": "9001"}
        cfg["database"] = {"driver": "QMYSQL", "database_name": "smartmeet",
                           "host": "127.0.0.1", "port": "3306",
                           "user": "smartmeet", "password": password}
        cfg["deployment"] = {"managed_by": MARKER}
        # Save before creating accounts so an interrupted run can reuse the password.
        with CONFIG.open("x", encoding="utf-8") as output:
            cfg.write(output)
    os.chown(CONFIG, 0, service_gid)
    os.chmod(CONFIG, 0o640)
    sql = "CREATE DATABASE IF NOT EXISTS smartmeet CHARACTER SET utf8mb4 COLLATE utf8mb4_unicode_ci;\n"
    for host in ("localhost", "127.0.0.1"):
        sql += f"CREATE USER IF NOT EXISTS 'smartmeet'@'{host}' IDENTIFIED BY '{password}';\n"
        sql += f"GRANT ALL PRIVILEGES ON smartmeet.* TO 'smartmeet'@'{host}';\n"
    root_mysql(sql)
    # Check the same TCP credentials that the Go application will use.
    with tempfile.NamedTemporaryFile(mode="w+", encoding="utf-8") as defaults:
        defaults.write("[client]\nuser=smartmeet\nhost=127.0.0.1\nport=3306\n"
                       f"password={password}\ndatabase=smartmeet\n")
        defaults.flush()
        run("mysql", f"--defaults-extra-file={defaults.name}", "--protocol=TCP",
            "--batch", "--skip-column-names", "--execute=SELECT 1", capture_output=True)


def install():
    env = os.environ.copy()
    env["DEBIAN_FRONTEND"] = "noninteractive"
    run("apt-get", "update", env=env)
    run("apt-get", "install", "-y", "mysql-server", env=env)
    run("systemctl", "enable", "--now", "mysql.service")
    try:
        grp.getgrnam("smartmeet")
    except KeyError:
        run("groupadd", "--system", "smartmeet")
    service_gid = grp.getgrnam("smartmeet").gr_gid
    try:
        account = pwd.getpwnam("smartmeet")
    except KeyError:
        run("useradd", "--system", "--gid", "smartmeet", "--no-create-home",
            "--home-dir", "/nonexistent", "--shell", "/usr/sbin/nologin", "smartmeet")
        account = pwd.getpwnam("smartmeet")
    if account.pw_uid == 0 or account.pw_gid != service_gid:
        raise RuntimeError("Existing service account needs manual review.")
    APP_DIR.parent.mkdir(parents=True, exist_ok=True)
    os.chmod(APP_DIR.parent, 0o755)
    APP_DIR.mkdir(exist_ok=True)
    os.chown(APP_DIR, 0, service_gid)
    os.chmod(APP_DIR, 0o750)
    configure_database(service_gid)
    staged_binary = APP_DIR / "signalserver.new"
    shutil.copyfile(BUNDLE / "signalserver", staged_binary)
    os.chmod(staged_binary, 0o755)
    os.replace(staged_binary, APP_DIR / "signalserver")
    unit_path = Path("/etc/systemd/system") / UNIT
    shutil.copyfile(BUNDLE / UNIT, unit_path)
    os.chmod(unit_path, 0o644)
    run("systemd-analyze", "verify", str(unit_path))
    run("systemctl", "daemon-reload")
    run("systemctl", "enable", UNIT)
    run("systemctl", "restart", UNIT)
    for _ in range(20):
        try:
            with urllib.request.urlopen("http://127.0.0.1:9001/healthz", timeout=1) as response:
                if response.status == 200 and response.read() == b"ok":
                    break
        except (urllib.error.URLError, TimeoutError):
            pass
        time.sleep(1)
    else:
        raise RuntimeError("Health check failed; inspect journalctl -u smartmeet-go-signal.")
    tables = set(root_mysql("SHOW TABLES FROM smartmeet;").splitlines())
    if not {"users", "meeting_events"}.issubset(tables):
        raise RuntimeError("Expected tables were not created.")
    print("Deployment passed: MySQL TCP login, users/meeting_events tables, HTTP health check.")
    print("Signal port: 9001; config: /opt/smartmeet/golangSignaling/signalserver.ini")
    run("systemctl", "is-active", "mysql.service", UNIT)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="Validate bundle without installing")
    args = parser.parse_args()
    preflight()
    if args.check:
        print("Preflight passed: Ubuntu 22.04 x86_64, binary and bundle checksums.")
        return
    if os.geteuid() != 0:
        raise RuntimeError("Run with sudo python3 install_local.py in the Ubuntu terminal.")
    os.umask(0o027)
    install()


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, RuntimeError, configparser.Error, subprocess.CalledProcessError) as error:
        print(f"Installation stopped: {error}", file=sys.stderr)
        if isinstance(error, subprocess.CalledProcessError) and error.stderr:
            print(error.stderr, file=sys.stderr)
        sys.exit(1)
