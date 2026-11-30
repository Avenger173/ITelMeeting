#!/usr/bin/env python3
"""Enable local RTC token issuance without copying the SFU secret off Linux."""
import configparser
import io
import json
import os
from pathlib import Path
import tempfile


def main():
    if os.geteuid() != 0:
        raise SystemExit("Run as root to read the private SFU configuration.")
    sfu = json.loads(Path("/etc/smartmeet-livekit/livekit.yaml").read_text())
    key, secret = next(iter(sfu["keys"].items()))
    path = Path("/opt/smartmeet/golangSignaling/signalserver.ini")
    stat = path.stat()
    config = configparser.ConfigParser(interpolation=None)
    config.read(path)
    if not config.has_section("database"):
        raise SystemExit("Existing business database configuration required.")
    gated = sfu.get("port") == 7885 and sfu.get("bind_addresses") == ["127.0.0.1"]
    if sfu.get("port") not in (7880, 7885) or (sfu.get("port") == 7885 and not gated):
        raise SystemExit("Unexpected SFU listener; configuration preserved.")
    if config.getboolean("rtc", "admission_enabled", fallback=False) and not gated:
        raise SystemExit("Refusing to downgrade RTC admission; run enable_admission.py.")
    config["rtc"] = {
        "enabled": "true", "url": f"ws://{sfu['rtc']['node_ip']}:7880",
        "api_key": key, "api_secret": secret, "ttl_seconds": "300",
        "admission_enabled": str(gated).lower(),
        "admission_listen": "0.0.0.0:7880", "upstream_url": "http://127.0.0.1:7885",
    }
    output = io.StringIO()
    config.write(output)
    fd, temporary = tempfile.mkstemp(prefix=".signalserver-", dir=path.parent)
    try:
        with os.fdopen(fd, "w", encoding="utf-8") as stream:
            os.fchmod(stream.fileno(), 0o640)
            os.fchown(stream.fileno(), stat.st_uid, stat.st_gid)
            stream.write(output.getvalue())
            stream.flush()
            os.fsync(stream.fileno())
        os.replace(temporary, path)
    finally:
        if os.path.exists(temporary):
            os.unlink(temporary)
    print("RTC enabled in the private Go configuration; database settings preserved.")


if __name__ == "__main__":
    main()
