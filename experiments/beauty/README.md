# 美颜处理验证

在 MSVC x64 环境中配置本目录的 CMake 工程，使用 Qt 6 Widgets/OpenGL/Test 与现有 OpenCV SDK；输出放在 `build/webrtc/beauty-checks`，不要开启真实摄像头。

```powershell
$env:PATH="D:/QT4.9.0/6.9.0/msvc2022_64/bin;D:/Opencv/opencv-4.8.0-windows/opencv/build/x64/vc16/bin;$env:PATH"
$env:QT_QPA_PLATFORM="windows"
$env:QT_FATAL_WARNINGS="1"
$env:SMARTMEET_BEAUTY_BENCHMARK="1"
.\build\webrtc\beauty-checks\smartmeet_beauty_check.exe -o build/webrtc/beauty-tests.txt,txt
```

覆盖参数边界/关闭旁路、CPU 色彩保护与窄图/ROI、GPU 上下方向和 BGR 通道/行对齐、分辨率切换、五档滤镜与 CPU 色彩参考、磨皮、GPU 不可用回退、GUI 表面/工作线程上下文及八次回收、面板初始化/重置/关闭。硬件路径不可用应报失败，不用跳过冒充通过。

可选 benchmark 使用相同自定义参数和合成肤色纹理，GPU 计入上传、三通道读回与结果复制，CPU 使用新自定义兼容实现；不含采集、虚拟背景、预览缩放、编码/网络和录制。每种尺寸 12 帧取排序中值，结果和面板截图保留在构建目录。它不是旧自然模式对比、完整会议 FPS 或音画同步报告。

2026-12-10 Release：13 项通过，启用 Qt 警告即失败；Debug 12 项通过，跳过仅用于 Release 对比的可选性能测量。NVIDIA RTX 4060 Laptop 两轮测量：720p GPU 中值 3.67–3.89ms / 自定义 CPU 33.52–37.53ms，1080p GPU 6.89–9.78ms / CPU 62.90–70.48ms。这里是两次运行各自中值的范围，不是置信区间；系统负载与 GPU 频率会影响结果，其他机器和真实会议需另测。
