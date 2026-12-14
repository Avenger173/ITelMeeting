import argparse
import base64
import ctypes
import importlib.util
import io
import json
import os
from pathlib import Path
import shutil
import socket
import subprocess
import sys
import time
import urllib.request

from PIL import Image


ROOT = Path(__file__).resolve().parents[2]
SPEC = importlib.util.spec_from_file_location("package_client", ROOT / "deploy/windows/package_client.py")
package = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(package)


def isolated_environment():
    environment = {name: value for name, value in os.environ.items()
                   if not name.upper().startswith(("SMARTMEET_", "QT_", "PYTHON", "CONDA", "VIRTUAL_ENV"))}
    system = Path(os.environ["SystemRoot"])
    environment["PATH"] = str(system / "System32") + os.pathsep + str(system)
    return environment


def free_port():
    with socket.socket() as reservation:
        reservation.bind(("127.0.0.1", 0))
        return reservation.getsockname()[1]


def request(port, path, payload=None):
    opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
    body = json.dumps(payload).encode() if payload is not None else None
    with opener.open(urllib.request.Request(f"http://127.0.0.1:{port}{path}", data=body,
                                          headers={"Content-Type": "application/json"}), timeout=5) as response:
        return json.load(response)


def wait_ready(process, port):
    deadline = time.monotonic() + 90
    while time.monotonic() < deadline:
        if process.poll() is not None:
            raise RuntimeError("Frozen vision helper exited before ready; inspect its log")
        try:
            health = request(port, "/healthz")
            if health.get("segment_ready") and health.get("detect_ready"):
                if health.get("llm_ready"):
                    raise RuntimeError("Vision helper must not enable the LLM")
                return health
        except (OSError, TimeoutError):
            pass
        time.sleep(0.2)
    raise RuntimeError("Frozen vision helper did not become ready")


def check_vision(directory, work, environment):
    processes = []
    logs = []
    try:
        for index in range(2):
            port = free_port()
            log = (work / f"vision-{index}.log").open("wb")
            logs.append(log)
            process = subprocess.Popen([str(directory / "vision/smartmeet_vision.exe"), "--port", str(port)],
                                       stdin=subprocess.PIPE, stdout=log, stderr=log, cwd=work, env=environment,
                                       creationflags=subprocess.CREATE_NO_WINDOW)
            processes.append((process, port))
        for process, port in processes:
            wait_ready(process, port)
        encoded = io.BytesIO()
        Image.new("RGB", (96, 64), (25, 30, 40)).save(encoded, "JPEG")
        payload = {"image_base64": base64.b64encode(encoded.getvalue()).decode(), "request_id": "package-fixture"}
        segmentation = request(processes[0][1], "/segment", payload)
        mask = Image.open(io.BytesIO(base64.b64decode(segmentation["mask_png_base64"])))
        assert segmentation["ok"] and mask.size == (96, 64)
        detection = request(processes[1][1], "/detect", payload)
        assert detection["ok"] and isinstance(detection["detections"], list)
        first, first_port = processes[0]
        first.stdin.write(b"stop\n")
        first.stdin.flush()
        first.stdin.close()
        assert first.wait(timeout=15) == 0
        assert request(processes[1][1], "/healthz")["segment_ready"]
        second, second_port = processes[1]
        second.stdin.close()
        assert second.wait(timeout=15) == 0
        for port in (first_port, second_port):
            with socket.socket() as probe:
                probe.settimeout(1)
                assert probe.connect_ex(("127.0.0.1", port)) != 0
        return {"segment": True, "detect": True, "dual_instance": True, "owner_eof_exit": True, "llm_disabled": True}
    finally:
        for process, port in processes:
            if process.poll() is None:
                process.kill()
                process.wait(timeout=10)
            if process.stdin and not process.stdin.closed:
                process.stdin.close()
        for log in logs:
            log.close()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--package", type=Path, required=True)
    parser.add_argument("--work-directory", type=Path, required=True)
    parser.add_argument("--skip-ui", action="store_true")
    parser.add_argument("--qt-probe", type=Path)
    parser.add_argument("--abi-only", action="store_true")
    arguments = parser.parse_args()
    directory = arguments.package.resolve()
    if arguments.abi_only:
        with os.add_dll_directory(str(directory)):
            bridge = ctypes.CDLL(str(directory / "smartmeet_rtc_bridge.dll"))
            bridge.smrtc_abi_version.restype = ctypes.c_uint32
            assert bridge.smrtc_abi_version() == 1
        return
    work = arguments.work_directory.resolve()
    if work.is_relative_to(ROOT):
        raise ValueError("Smoke-test working directory must be outside the source tree")
    work.mkdir(parents=True, exist_ok=False)
    environment = isolated_environment()
    environment.update(TEMP=str(work), TMP=str(work), SMARTMEET_ACCOUNT_CACHE_DIR=str(work / "account-cache"))
    manifest = json.loads((directory / "package-manifest.json").read_text(encoding="utf-8"))
    assert manifest["configuration"] == "Release" and manifest["architecture"] == "x64"
    assert manifest["files"] == package.inventory(directory), "Package inventory/hash mismatch"
    package.check_payload(directory)
    assert not package.collect_runtime(directory, (), system_directory=Path(os.environ["SystemRoot"]) / "System32")
    subprocess.run([sys.executable, str(Path(__file__).resolve()), "--package", str(directory), "--work-directory", str(work),
                    "--abi-only"], cwd=work, env=environment, check=True, timeout=30, creationflags=subprocess.CREATE_NO_WINDOW)
    result = {"manifest": True, "release_imports": True, "rtc_abi": True, "minimal_path": environment["PATH"]}
    if manifest["with_vision"]:
        result["vision"] = check_vision(directory, work, environment)
    if arguments.qt_probe:
        probe = directory / "smartmeet_package_vision_check.exe"
        if probe.exists():
            raise ValueError("Probe destination already exists")
        shutil.copy2(arguments.qt_probe, probe)
        try:
            command = [str(probe), str(work / "qt-vision")]
            if not manifest["with_vision"]:
                command.append("--expect-unavailable")
            with (work / "qt-vision.log").open("wb") as log:
                subprocess.run(command, cwd=work, env=environment, stdout=log, stderr=subprocess.STDOUT,
                               check=True, timeout=50, creationflags=subprocess.CREATE_NO_WINDOW)
            result["qt_vision_ownership" if manifest["with_vision"] else "vision_absence_isolated"] = True
        finally:
            probe.unlink()
    if not arguments.skip_ui:
        with (work / "ui.log").open("wb") as log:
            subprocess.run([str(Path(os.environ["SystemRoot"]) / "System32/WindowsPowerShell/v1.0/powershell.exe"),
                            "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(Path(__file__).with_name("check_ui.ps1")),
                            "-Executable", str(directory / "SmartMeet.exe"), "-WorkDirectory", str(work)],
                           cwd=work, env=environment, stdout=log, stderr=subprocess.STDOUT, check=True, timeout=60,
                           creationflags=subprocess.CREATE_NO_WINDOW)
        result["ui"] = json.loads((work / "ui.json").read_text(encoding="utf-8-sig"))
    assert manifest["files"] == package.inventory(directory), "Smoke test changed the package"
    (work / "receipt.json").write_text(json.dumps(result, indent=2, ensure_ascii=False), encoding="utf-8")
    display = dict(result)
    if "ui" in display:
        display["ui"] = {name: value for name, value in display["ui"].items() if name != "loaded_modules"}
    print(json.dumps(display, ensure_ascii=False))


if __name__ == "__main__":
    main()
