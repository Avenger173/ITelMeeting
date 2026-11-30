import os
import subprocess
import sys


def main():
    prefixes = tuple("注意: 包含文件:".encode(encoding) for encoding in ("utf-8", "gbk"))
    environment = dict(os.environ, VSLANG="1033")
    with subprocess.Popen(sys.argv[1:], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=environment) as compiler:
        for line in compiler.stdout:
            for prefix in prefixes:
                if line.startswith(prefix):
                    line = b"Note: including file:" + line[len(prefix):]
                    break
            sys.stdout.buffer.write(line)
            sys.stdout.buffer.flush()
        return compiler.wait()


if __name__ == "__main__":
    raise SystemExit(main())
