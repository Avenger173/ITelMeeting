# 采集源确认测试

要求 Windows、MSVC、Qt 6、OpenCV 和可用的 0 号摄像头。在项目根目录的 MSVC 开发终端运行：

```powershell
cmake -S experiments/capture_source -B build/webrtc/capture-source -G Ninja `
  -DCMAKE_BUILD_TYPE=Debug -DCMAKE_PREFIX_PATH=D:/QT4.9.0/6.9.0/msvc2022_64
cmake --build build/webrtc/capture-source -j 2
$env:PATH="D:\QT4.9.0\6.9.0\msvc2022_64\bin;D:\Opencv\opencv-4.8.0-windows\opencv\build\x64\vc16\bin;$env:PATH"
build/webrtc/capture-source/smartmeet_capture_source_smoke.exe
```

程序临时显示红色测试窗口，依次切换摄像头、该窗口、摄像头；验证每次 `captureSourceApplied` 均在新源帧之后到达，并检查窗口画面的颜色。结果输出到控制台，视频帧只在内存中使用。退出码 0 表示通过；2 表示摄像头不可用；5 表示 20 秒内未完成。

2026-11-28 本机实测三阶段均通过，退出码 0。该测试检查采集层；传输与角色权限另见 [Qt RTC 联调](../qt_rtc/README.md)。
