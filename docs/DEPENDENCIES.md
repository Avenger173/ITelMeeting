# 构建依赖

- Windows x64：C++17 / MSVC 2022、Qt 6（含 OpenGL、OpenGLWidgets）、OpenCV、FFmpeg、CMake。WebRTC SDK 及桥接构建见 [RTC 文档](../rtc/README.md)。
- Go：以 `golangSignaling/go.mod` 为准；仅支持 MySQL 存储后端。
- Python：以各服务的 requirements 为准，使用独立虚拟环境。服务器支持 Ubuntu 22.04 的 Python 3.10；Windows 现有 Python 3.12 仍可使用。

## RNNoise 模型

模型生成的 C 文件较大，不直接提交 Git；构建前在仓库根目录运行：

```powershell
python .\third_party\rnnoise\fetch_model.py
```

下载器按固定版本及摘要准备模型文件，不将产物上传仓库。上游说明和许可见 [README](../third_party/rnnoise/README) 与 [COPYING](../third_party/rnnoise/COPYING)。不要把 RNNoise 降噪称为回声消除或完整音频 3A。

## 视觉与语音模型

关键点轮廓效果使用 C++ OpenCV DNN，手动准备 [YuNet / Face Mesh 资源](../models/face/README.md)，约2.7 MB，包含上游许可和固定摘要。它与 Python 分割/YOLO 服务独立，模型缺失时轮廓效果旁路；不新增服务端负载，也不等同人脸身份识别。

人像分割、YOLO 模型由 [本地 AI 服务](../pythonAiService/README.md) 使用；SenseVoice 与 Silero VAD 的版本、固定摘要、许可与安装见 [语音服务](../pythonMeetingService/README.md)。模型许可和可用性需单独核对，不因开源客户端代码而自动获得任意商业使用权限。
