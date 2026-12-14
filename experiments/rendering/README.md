# 预览显示验证

以 MSVC x64、Qt 6 Widgets/OpenGL/OpenGLWidgets/Test 构建本目录到 `build/webrtc/render-checks`（Debug）及 `render-checks-release`。原生 Windows 平台运行 `smartmeet_render_check.exe`；建议 `QT_FATAL_WARNINGS=1`，不打开摄像头、注册账号或连接业务服务。

覆盖 raster 共享引用、原生硬件 GL、RGB/RGBA/预乘透明度、奇数宽与自定义行步长、方向/色彩/留边、覆盖层不改源图、突发最新画面、缩放不重新上传、隐藏恢复、跨窗口重挂载、六视图重复销毁和尺寸超限回退。截图仅是合成色块，在构建目录；不打包用户视频。GPU 条件不满足应明确失败，不以跳过冒充硬件验证通过。

2026-12-14 Debug/Release 均14项通过，无 Qt 警告。绘制前1000次提交被合并为一次最终图上传，是单控件更新合并验证，不是跨线程生产者队列或真实会议性能证明。边界见 [开发记录](../../docs/development/gpu-beauty.md#第三轮纹理预览与显示层叠框已实现待会议验收)。
