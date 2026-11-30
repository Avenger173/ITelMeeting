"""Linux/root diagnostic: summarize SFU UDP headers, never capture payloads."""

import collections
import json
import re
import subprocess


result = subprocess.run(["tcpdump", "-n", "-i", "ens33", "-s", "42", "-q", "-c", "120",
                         "udp port 7882"], capture_output=True, text=True, timeout=35)
result.check_returncode()
routes = collections.Counter()
for line in result.stdout.splitlines():
    match = re.search(r"IP ([\d.]+)\.(\d+) > ([\d.]+)\.(\d+): UDP", line)
    if match:
        source, source_port, target, target_port = match.groups()
        routes[(source, source_port, target, target_port)] += 1
report = [{"source": f"{source}:{source_port}", "target": f"{target}:{target_port}",
           "datagrams": count} for (source, source_port, target, target_port), count in routes.items()]
print(json.dumps(report, indent=2))
assert any(target_port == "7882" for _, _, _, target_port in routes), "No inbound SFU UDP traffic"
assert any(source_port == "7882" for _, source_port, _, _ in routes), "No outbound SFU UDP traffic"
print("PASS: bidirectional traffic on the SFU's configured UDP port.")
