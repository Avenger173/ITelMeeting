"""Run the native probe with short-lived tokens in the child environment."""

import argparse
import json
import os
from pathlib import Path
import re
import subprocess
import time


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--ssh-config", required=True)
    parser.add_argument("--ssh-host", default="smartmeet-local")
    parser.add_argument("--exe", required=True, type=Path)
    parser.add_argument("--codec", choices=("vp8", "h264"), default="vp8")
    parser.add_argument("--seconds", type=int, default=12)
    parser.add_argument("--debug-stats", action="store_true")
    args = parser.parse_args()
    tokens = subprocess.run(
        ["ssh", "-F", args.ssh_config, "-o", "BatchMode=yes", args.ssh_host,
         "cat /home/user/smartmeet-livekit/probe_tokens.json"],
        capture_output=True, check=True, timeout=10)
    data = json.loads(tokens.stdout)
    if data["expires_at"] - time.time() < 90:
        raise SystemExit("Refresh the prototype tokens before running this test.")
    env = os.environ.copy()
    env["SMARTMEET_RTC_URL"] = data["url"]
    env["SMARTMEET_RTC_CODEC"] = args.codec
    env["SMARTMEET_RTC_SECONDS"] = str(args.seconds)
    if args.debug_stats:
        env["SMARTMEET_RTC_DEBUG_STATS"] = "1"
    for suffix, participant in zip(("A", "B"), data["participants"]):
        env["SMARTMEET_RTC_ID_" + suffix] = participant["identity"]
        env["SMARTMEET_RTC_TOKEN_" + suffix] = participant["token"]
    executable = args.exe.resolve()
    processes = []
    result_code = 0
    try:
        for peer in ("A", "B"):
            child_env = env.copy()
            child_env["SMARTMEET_RTC_PEER"] = peer
            processes.append(subprocess.Popen([str(executable)], env=child_env,
                cwd=executable.parent, stdout=subprocess.PIPE, stderr=subprocess.PIPE))
        for process in processes:
            stdout, stderr = process.communicate(timeout=max(45, args.seconds + 30))
            output = (stdout + stderr).decode("utf-8", errors="replace")
            output = re.sub(r"eyJ[A-Za-z0-9_-]+\.[A-Za-z0-9_-]+\.[A-Za-z0-9_-]+", "[TOKEN REDACTED]", output)
            print(output)
            if process.returncode:
                result_code = 1
    finally:
        for process in processes:
            if process.poll() is None:
                process.kill()
                process.communicate()
    raise SystemExit(result_code)


if __name__ == "__main__":
    main()
