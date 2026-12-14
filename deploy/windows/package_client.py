import argparse
import configparser
from datetime import datetime, timezone
import hashlib
import ipaddress
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import zipfile


ROOT = Path(__file__).resolve().parents[2]
DEBUG_RUNTIME = re.compile(r"(?:ucrtbased|vcruntime\d+(?:_\d+)?d|msvcp\d+(?:_\d+)?d|Qt6\w+d|opencv_world\d+d)\.dll$", re.I)
REQUIRED = ("SmartMeet.exe", "smartmeet_rtc_bridge.dll", "livekit.dll", "livekit_ffi.dll", "platforms/qwindows.dll",
            "vcruntime140.dll", "vcruntime140_1.dll", "msvcp140.dll")


def validate_host(value):
    try:
        address = ipaddress.IPv4Address(value)
        if address.is_unspecified or address.is_multicast or str(address) == "255.255.255.255":
            raise ValueError()
    except ipaddress.AddressValueError:
        if len(value) > 253 or not all(re.fullmatch(r"[A-Za-z0-9](?:[A-Za-z0-9-]{0,61}[A-Za-z0-9])?", part) for part in value.split(".")):
            raise ValueError("Use an IPv4 address or DNS hostname, not a URL or credentials") from None
        if re.fullmatch(r"[0-9.]+", value):
            raise ValueError("Invalid IPv4 address")
    return value


def client_config(host, with_vision):
    host = validate_host(host)
    return ("[network]\nactive_profile=local\n\n[profile.local]\n"
            f"signal_url=ws://{host}:9001\nmedia_transport=webrtc\n\n"
            "[media]\ntransport=webrtc\n\n[recording]\ndirectory=D:/SmartMeetData/Recordings\n\n"
            "[rendering]\npreview_backend=auto\n\n"
            "[ai]\nassistant_transport=server\n"
            f"vision_auto_start={'true' if with_vision else 'false'}\n"
            "vision_log_directory=D:/SmartMeetData/Logs/Vision\n"
            "virtual_bg_enabled=false\nvirtual_bg_mode=off\nvirtual_bg_blur_strength=45\n")


def check_release_cache(build):
    contents = (build / "CMakeCache.txt").read_text(encoding="utf-8")
    if not re.search(r"^CMAKE_BUILD_TYPE:STRING=Release$", contents, re.M):
        raise ValueError("Only a single-config Release build can be packaged")
    if not re.search(r"^SMARTMEET_ENABLE_RTC:BOOL=ON$", contents, re.M):
        raise ValueError("The RTC bridge must be enabled")


def pe_imports(path):
    import pefile
    with pefile.PE(str(path), fast_load=True) as binary:
        if binary.FILE_HEADER.Machine != 0x8664:
            raise ValueError(f"Not an x64 executable: {path.name}")
        binary.parse_data_directories(directories=[pefile.DIRECTORY_ENTRY['IMAGE_DIRECTORY_ENTRY_IMPORT'],
                                                  pefile.DIRECTORY_ENTRY['IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT']])
        return [entry.dll.decode("ascii") for attribute in ("DIRECTORY_ENTRY_IMPORT", "DIRECTORY_ENTRY_DELAY_IMPORT")
                for entry in getattr(binary, attribute, [])]


def collect_runtime(directory, search_directories, inspect=pe_imports, system_directory=None):
    system_directory = system_directory or Path(os.environ["SystemRoot"]) / "System32"
    vision_directory = directory / "vision"
    vision_libraries = vision_directory / "_internal"
    vision_directories = tuple(path for path in vision_directory.rglob("*") if path.is_dir())
    pending = list(directory.rglob("*.dll")) + list(directory.rglob("*.exe")) + list(directory.rglob("*.pyd"))
    visited = set()
    copied = []
    while pending:
        binary = pending.pop()
        if binary in visited:
            continue
        visited.add(binary)
        if DEBUG_RUNTIME.fullmatch(binary.name):
            raise ValueError(f"Debug runtime is not distributable: {binary.name}")
        in_vision = binary.is_relative_to(vision_directory)
        bundled_directories = (vision_libraries, vision_directory, *vision_directories) if in_vision else (directory,)
        for dependency in inspect(binary):
            if DEBUG_RUNTIME.fullmatch(dependency):
                raise ValueError(f"Debug import in {binary.name}: {dependency}")
            if dependency.lower().startswith(("api-ms-", "ext-ms-")):
                continue
            available = next((location / dependency for location in (binary.parent, *bundled_directories, *search_directories)
                              if (location / dependency).is_file()), None)
            if available is None:
                if (system_directory / dependency).is_file() and not dependency.lower().startswith(("msvcp", "vcruntime", "concrt")):
                    continue
                raise ValueError(f"Unresolved dependency {dependency} in {binary.name}")
            target = (vision_libraries if in_vision else directory) / dependency
            if available.is_relative_to(directory):
                pending.append(available)
            else:
                if not target.exists():
                    shutil.copy2(available, target)
                    copied.append(target.relative_to(directory).as_posix())
                pending.append(target)
    return copied


def sha256(path):
    with path.open("rb") as contents:
        return hashlib.file_digest(contents, "sha256").hexdigest()


def copy_face_resources(destination, source, manifest_path=None):
    manifest_path = manifest_path or ROOT / "models/face/manifest.json"
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    expected_names = {"face_mesh.onnx", "yunet.onnx", "mesh-LICENSE.txt", "yunet-LICENSE.txt"}
    if manifest.get("format") != 1 or set(manifest.get("files", {})) != expected_names:
        raise ValueError("Face resource manifest is incomplete")
    for name, expected in manifest["files"].items():
        resource = source / name
        if resource.is_symlink() or not resource.is_file() or resource.stat().st_size != expected["bytes"] or sha256(resource) != expected["sha256"]:
            raise ValueError("Face resources missing or invalid; run python models/face/fetch_models.py")
    target = destination / "models/face"
    target.mkdir(parents=True)
    for name in expected_names:
        shutil.copy2(source / name, target / name)
    shutil.copy2(manifest_path, target / "manifest.json")


def inventory(directory):
    return {path.relative_to(directory).as_posix(): {"bytes": path.stat().st_size,
                                                    "sha256": sha256(path)}
            for path in sorted(directory.rglob("*")) if path.is_file() and path.name != "package-manifest.json"}


def check_payload(directory):
    forbidden = {"ai_service.ini", "signalserver.ini", "meeting_service.ini", ".env"}
    for path in directory.rglob("*"):
        if path.is_symlink():
            raise ValueError("Package must not contain symbolic links")
        if path.name in forbidden or path.suffix.lower() in {".sql", ".pdb", ".log", ".pt", ".jpg", ".login-session"}:
            raise ValueError(f"Unexpected private/development payload: {path.name}")
    for name in REQUIRED:
        if not (directory / name).is_file():
            raise ValueError(f"Missing required runtime: {name}")
    config = configparser.ConfigParser(interpolation=None)
    config.read(directory / "smartmeet.ini", encoding="utf-8")
    if config.get("ai", "assistant_transport") != "server":
        raise ValueError("Packaged assistants must use the authenticated server gateway")


def run(command, log, environment):
    with log.open("ab") as output:
        result = subprocess.run([str(part) for part in command], cwd=ROOT, env=environment,
                                stdout=output, stderr=subprocess.STDOUT)
    if result.returncode:
        raise RuntimeError(f"Command failed ({result.returncode}); inspect {log}")


def msvc_environment(vsdevcmd):
    if not vsdevcmd.is_file() or re.search(r'["&|<>%\r\n]', str(vsdevcmd)):
        raise ValueError("Invalid VsDevCmd path")
    command = f'"{os.environ["ComSpec"]}" /u /d /s /c "call "{vsdevcmd}" -arch=x64 -host_arch=x64 >nul && set"'
    result = subprocess.run(command,
                            capture_output=True, check=True)
    environment = os.environ.copy()
    for line in result.stdout.decode("utf-16le").splitlines():
        name, separator, value = line.partition("=")
        if separator and name and not name.startswith("="):
            environment[name] = value
    return environment


def freeze_vision(arguments, work, environment, log):
    environment = environment.copy()
    environment["PYINSTALLER_CONFIG_DIR"] = str(work / "pyinstaller-cache")
    data = ROOT / "pythonAiService"
    for name in ("portrait_segmentation.onnx", "yolo11n.onnx"):
        if not (data / "models" / name).is_file():
            raise ValueError(f"Missing local vision model: {name}")
    run([arguments.python, "-m", "PyInstaller", "--noconfirm", "--onedir", "--console", "--name", "smartmeet_vision",
         "--distpath", work / "vision-dist", "--workpath", work / "vision-build", "--specpath", work,
         "--paths", data, "--hidden-import", "main", "--collect-submodules", "uvicorn",
         "--collect-all", "onnxruntime", "--exclude-module", "tkinter", "--exclude-module", "pytest",
         "--exclude-module", "torch", "--exclude-module", "torchvision", "--exclude-module", "transformers",
         "--exclude-module", "matplotlib", "--exclude-module", "cv2", "--exclude-module", "pandas",
         "--add-data", f"{data / 'vision_service.ini'};.",
         "--add-data", f"{data / 'models' / 'portrait_segmentation.onnx'};models",
         "--add-data", f"{data / 'models' / 'yolo11n.onnx'};models", data / "vision_worker.py"], log, environment)
    return work / "vision-dist" / "smartmeet_vision"


def main():
    parser = argparse.ArgumentParser(description="Build an isolated Windows x64 Release test package without server secrets")
    parser.add_argument("--server-host", required=True, type=validate_host)
    parser.add_argument("--with-vision", action="store_true")
    parser.add_argument("--with-face-effects", action="store_true")
    parser.add_argument("--skip-build", action="store_true")
    parser.add_argument("--output", type=Path, default=ROOT / "build" / "packages")
    parser.add_argument("--build-directory", type=Path, default=ROOT / "build/webrtc/qt-main-release")
    parser.add_argument("--qt-root", type=Path, default=Path("D:/QT4.9.0/6.9.0/msvc2022_64"))
    parser.add_argument("--opencv-bin", type=Path, default=Path("D:/Opencv/opencv-4.8.0-windows/opencv/build/x64/vc16/bin"))
    parser.add_argument("--ffmpeg-root", type=Path, default=Path("D:/lib/ffmpeg-7.1.1-full_build-shared"))
    parser.add_argument("--vsdevcmd", type=Path, default=Path("D:/VS2022/Common7/Tools/VsDevCmd.bat"))
    parser.add_argument("--cmake", type=Path, default=Path("D:/cmake-4.1.2/bin/cmake.exe"))
    parser.add_argument("--ninja", type=Path, default=Path("D:/MinGW/mingw64/bin/ninja.exe"))
    parser.add_argument("--python", type=Path, default=ROOT / "pythonAiService/.venv/Scripts/python.exe")
    arguments = parser.parse_args()
    if os.name != "nt":
        parser.error("Run on Windows x64 with the project's MSVC dependencies installed")
    output = arguments.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    identifier = "SmartMeet-win-x64-" + datetime.now(timezone.utc).strftime("%Y%m%dT%H%M%S%fZ")
    work = output / (identifier + "-work")
    work.mkdir()
    log = work / "build.log"
    environment = msvc_environment(arguments.vsdevcmd)
    temporary = work / "temp"
    temporary.mkdir()
    environment.update(TEMP=str(temporary), TMP=str(temporary))
    build = arguments.build_directory.resolve()
    if not arguments.skip_build:
        print("Building the Release client and separate Release RTC bridge...", flush=True)
        run([arguments.cmake, "-S", ROOT, "-B", build, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release",
             f"-DCMAKE_MAKE_PROGRAM={arguments.ninja.as_posix()}", f"-DCMAKE_PREFIX_PATH={arguments.qt_root.as_posix()}",
             "-DSMARTMEET_ENABLE_RTC=ON"], log, environment)
        run([arguments.cmake, "--build", build, "--parallel", "2"], log, environment)
    check_release_cache(build)
    stage = output / identifier
    stage.mkdir()
    for name in REQUIRED[:4]:
        shutil.copy2(build / name, stage / name)
    run([arguments.qt_root / "bin/windeployqt.exe", "--release", "--no-compiler-runtime", "--no-translations", "--no-ffmpeg",
         "--dir", stage, stage / "SmartMeet.exe"], log, environment)
    if arguments.with_vision:
        print("Freezing the local vision runtime (no developer venv or API configuration)...", flush=True)
        shutil.copytree(freeze_vision(arguments, work, environment, log), stage / "vision")
    if arguments.with_face_effects:
        copy_face_resources(stage, ROOT / "models/face")
    (stage / "smartmeet.ini").write_text(client_config(arguments.server_host, arguments.with_vision), encoding="utf-8")
    (stage / "qt.conf").write_text("[Paths]\nPrefix=.\nPlugins=.\n", encoding="utf-8")
    redist = Path(environment["VCToolsRedistDir"]) / "x64/Microsoft.VC143.CRT"
    for library in redist.glob("*.dll"):
        shutil.copy2(library, stage / library.name)
    search = (redist, arguments.ffmpeg_root / "bin", arguments.opencv_bin, arguments.qt_root / "bin", build)
    collect_runtime(stage, search)
    notices = stage / "notices"
    notices.mkdir()
    shutil.copy2(ROOT / "third_party/rnnoise/COPYING", notices / "RNNoise-COPYING.txt")
    shutil.copy2(arguments.ffmpeg_root / "LICENSE", notices / "FFmpeg-LICENSE.txt")
    shutil.copy2(ROOT / "docs/DEPENDENCIES.md", notices / "DEPENDENCIES.md")
    (notices / "DISTRIBUTION.txt").write_text(
        "Local evaluation build, not a public release. Review the licenses and redistribution obligations for Qt, "
        "FFmpeg (including its enabled codecs), OpenCV, LiveKit/WebRTC, Python packages and model weights before distribution. "
        "Shipping these notices alone does not establish license compliance. No API keys or server database are included.\n", encoding="utf-8")
    (stage / "START-HERE.txt").write_text(
        "解压到有写入权限的完整目录后，直接双击 SmartMeet.exe；不要只复制 exe。\n"
        "不需要安装 Qt、Python 或打开服务终端。服务器仍须开机，默认连接本次指定的局域网地址。\n"
        "修改 smartmeet.ini 的信令地址可切换服务；本包仅用于局域网测试，公网须配置 WSS/TLS/TURN。\n"
        "录像与视觉日志默认 D:/SmartMeetData；没有 D 盘请先修改 smartmeet.ini。\n"
        f"本地视觉模块：{'已包含（自动启动，初次加载模型需等待）' if arguments.with_vision else '未包含（会议、美颜、降噪和服务器问答仍可使用）'}。\n"
          f"关键点轮廓资源：{'已包含，开启美颜面板中的自然瘦脸/大眼使用' if arguments.with_face_effects else '未包含，基础美颜与滤镜仍可使用'}。\n"
        "本包为本地评估产物，公开发布前需完成第三方许可与模型授权核查。\n", encoding="utf-8-sig")
    check_payload(stage)
    revision = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip()
    dirty = bool(subprocess.check_output(["git", "status", "--porcelain"], cwd=ROOT))
    manifest = {"format": 1, "configuration": "Release", "architecture": "x64", "git_revision": revision,
                "with_face_effects": arguments.with_face_effects,
                "source_dirty": dirty, "with_vision": arguments.with_vision, "files": inventory(stage)}
    (stage / "package-manifest.json").write_text(json.dumps(manifest, ensure_ascii=False, indent=2), encoding="utf-8")
    destination = stage
    archive = output / (identifier + ".zip")
    pending_archive = archive.with_suffix(".zip.partial")
    print("Checking completed; writing archive...", flush=True)
    with zipfile.ZipFile(pending_archive, "x", zipfile.ZIP_DEFLATED, compresslevel=6) as package:
        for path in sorted(destination.rglob("*")):
            if path.is_file():
                package.write(path, path.relative_to(output))
    digest = sha256(pending_archive)
    pending_archive.rename(archive)
    archive.with_suffix(".zip.sha256").write_text(f"{digest}  {archive.name}\n", encoding="ascii")
    print(json.dumps({"directory": str(destination), "archive": str(archive), "sha256": digest,
                      "files": len(manifest["files"]), "with_vision": arguments.with_vision}, ensure_ascii=False))


if __name__ == "__main__":
    main()
