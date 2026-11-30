import argparse
import json
from pathlib import Path
import subprocess


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--executable", required=True)
    parser.add_argument("--stdout", required=True)
    parser.add_argument("--stderr", required=True)
    args = parser.parse_args()
    executable = Path(args.executable).resolve(strict=True)
    with open(args.stdout, "ab", buffering=0) as output, open(args.stderr, "ab", buffering=0) as errors:
        client = subprocess.Popen([str(executable)], cwd=executable.parent, stdin=subprocess.DEVNULL,
                                  stdout=output, stderr=errors, close_fds=True,
                                  creationflags=subprocess.DETACHED_PROCESS | subprocess.CREATE_NEW_PROCESS_GROUP)
    print(json.dumps({"pid": client.pid}))


if __name__ == "__main__":
    main()
