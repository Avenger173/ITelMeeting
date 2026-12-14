# Windows 客户端测试包

面向 Windows 10/11 x64 的 Release 目录包；解压后双击 `SmartMeet.exe`，无需安装 Qt、Python 或手动启动本机服务。Ubuntu 上的 Go、MySQL、LiveKit、AI 和 ASR 仍须运行。本包不包含服务器，也不用于离线问答。

## 构建

先按 [依赖说明](../../docs/DEPENDENCIES.md) 与 [RTC 说明](../../rtc/README.md) 准备 MSVC、Qt、FFmpeg、OpenCV、RNNoise 数据和 LiveKit SDK。工具默认路径与当前开发机一致，可通过 `--help` 调整；CMake 中的第三方库路径也须匹配本机。

在仓库根目录执行：

```powershell
$env:TEMP="$PWD\build\packaging-temp"
$env:TMP=$env:TEMP
New-Item -ItemType Directory -Force $env:TEMP | Out-Null
.\pythonAiService\.venv\Scripts\python.exe -m pip install --no-cache-dir -r .\deploy\windows\requirements-packaging.txt
.\pythonAiService\.venv\Scripts\python.exe .\deploy\windows\package_client.py --server-host 192.168.16.132 --with-vision
```

- `--server-host` 仅接收 IPv4 / 域名，生成全新的非敏感 `smartmeet.ini`，不复制开发者配置。当前端口为 9001；局域网明文配置不能直接作为公网安全配置。
- `--with-vision` 将视觉 helper、独立 Python 运行时及 `pythonAiService/models/` 下的人像分割、YOLO ONNX 模型一起打包。缺少模型立即失败；不下载模型，不打包训练环境、Torch、ASR 或 LLM 密钥。模型授权仍需单独核查。
- `--with-face-effects` 独立包含 [人脸模型](../../models/face/README.md) 与两份许可，用于 C++ 本机自然瘦脸/大眼；不依赖 `--with-vision` 或 Python 运行时。先运行 `python models/face/fetch_models.py`；构建核对所有资源摘要，不自动下载。不包含时面板显示模型不可用，基础功能不受影响。
- 不加该参数得到基础包：会议、服务器问答/转写、美颜、RNNoise 可用，虚拟背景和 YOLO 未包含，不自动寻找开发机 Python。
- 自动构建 `build/webrtc/qt-main-release`，RTC 桥接始终独立使用 Release C ABI。只接受 Release + RTC 构建，递归检查 x64 DLL、延迟导入、缺失依赖及 Debug CRT；FFmpeg 使用项目自己的构建，不用 Qt 附带的精简版覆盖。
- 默认产物在 `build/packages/`：完整目录、ZIP、SHA-256；构建日志位于同次 `*-work/`。每次使用新目录，不覆盖已有包；失败残留目录不代表成功，只使用成功命令返回且配套摘要文件存在的 ZIP。
- 文件清单记录每个文件的 SHA-256、源码提交及是否存在未提交改动。只有明确复用已构建产物时才使用 `--skip-build`，其新鲜度由操作者确认。

## 使用

包内需保留 `Qt6OpenGLWidgets.dll`。视频预览默认使用纹理显示，兼容设置为 `[rendering] preview_backend=raster`，重开客户端生效；不需要改变 Ubuntu 服务或媒体地址。

1. 将 ZIP **完整解压**到可读写目录；不要只搬运 exe，不从 ZIP 内直接运行。
2. Ubuntu 开机并可达，检查 `smartmeet.ini` 的业务地址。RTC 地址由已认证服务签发，不在客户端放服务端密钥。
3. 双击 exe → 登录 → 创建 / 加入会议。视觉功能首次开启时自动后台加载，关闭客户端时回收；不会要求用户打开 Python 终端。
4. 录像和视觉日志仍默认使用 `D:/SmartMeetData/`。没有 D 盘先改配置，不自动挤占 C 盘。账号密码和 LLM Key 不随包分发。

这是**本地评估包，不是正式公开发行版**。包内附依赖说明和部分上游许可；它们不能代替 Qt、FFmpeg 编译选项与编解码器、LiveKit/WebRTC、Python 依赖及模型的完整再分发合规核查。

## 验证

```powershell
.\pythonAiService\.venv\Scripts\python.exe -m unittest discover -s deploy/windows/tests -v
.\pythonAiService\.venv\Scripts\python.exe .\experiments\packaging\check_package.py --package "完整解压目录" --work-directory "D:/SmartMeetData/PackageSmoke/新的目录名"
```

第二个命令需要桌面会话：清空开发环境变量及 PATH、从源码树外启动，核对清单与 Release 依赖、RTC ABI、双实例视觉推理和正常退出。仅使用合成图片，不采集摄像头、不注册账号、不调用付费模型；测试回执保留在指定 D 盘目录。尚不能替代无开发环境的新 Windows 机器测试、真实摄像头/麦克风、会议问答质量及公网弱网验收。
