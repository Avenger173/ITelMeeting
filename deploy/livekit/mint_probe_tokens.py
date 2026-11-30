#!/usr/bin/env python3
"""Mint short-lived, room-scoped tokens for the standalone native prototype."""

import base64
import hashlib
import hmac
import json
import os
from pathlib import Path
import pwd
import secrets
import time


def encoded(value):
    return base64.urlsafe_b64encode(json.dumps(value, separators=(",", ":")).encode()).rstrip(b"=")


def main():
    if os.geteuid() != 0:
        raise SystemExit("Token minting requires access to the private SFU configuration.")
    config = json.loads(Path("/etc/smartmeet-livekit/livekit.yaml").read_text())
    api_key, secret = next(iter(config["keys"].items()))
    room = "smartmeet-probe-" + secrets.token_hex(6)
    issued = int(time.time())
    data = {"url": f"ws://{config['rtc']['node_ip']}:7880", "room": room,
            "expires_at": issued + 900, "participants": []}
    for suffix in ("a", "b"):
        identity = room + "_" + suffix
        payload = {"iss": api_key, "sub": identity, "iat": issued,
                   "nbf": issued - 5, "exp": issued + 900,
                   "video": {"roomJoin": True, "room": room,
                             "canPublish": True, "canSubscribe": True,
                             "canPublishData": True}}
        message = encoded({"alg": "HS256", "typ": "JWT"}) + b"." + encoded(payload)
        signature = base64.urlsafe_b64encode(hmac.new(secret.encode(), message, hashlib.sha256).digest()).rstrip(b"=")
        data["participants"].append({"identity": identity, "token": (message + b"." + signature).decode()})
    account = pwd.getpwnam("user")
    output = Path(account.pw_dir) / "smartmeet-livekit" / "probe_tokens.json"
    output.parent.mkdir(mode=0o700, exist_ok=True)
    descriptor = os.open(output, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
    with os.fdopen(descriptor, "w", encoding="utf-8") as target:
        json.dump(data, target)
    os.chown(output, account.pw_uid, account.pw_gid)
    os.chmod(output, 0o600)
    print("Prototype tokens refreshed for one room; expiry 15 minutes. Token values suppressed.")


if __name__ == "__main__":
    main()
