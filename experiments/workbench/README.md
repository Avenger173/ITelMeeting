# 工作台验证（D3）

首页只提供真实入口：内置会议和本地录制目录，不提供下载/卸载，也不提前展示未实现的转写和纪要。

## 本机复测

在项目根目录执行；需要已构建的 Qt RTC Debug 程序、Windows UI Automation、Python 与 Pillow：

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\experiments\workbench\check_navigation.ps1
```

检查按需创建会议、D 盘录制路径、菜单返回、关闭会议返回、重复进入及关闭首页退出；截图保存至 `build/webrtc/workbench-*.png`。仅控制脚本启动的进程。

加 `-WithMedia` 会使用随机临时账号连接本地 Go/SFU，两次真实采集并发布，再销毁会议模块、重新进入；需要 Ubuntu 服务在线且摄像头/麦克风可用。测试恢复原记住账号设置，打印临时用户名但不打印密码；临时账号及事件需通过本地部署测试清理流程删除，不删除真实账号。

## 目录单测

在 MSVC 开发环境中构建，设置 `Qt6_DIR` 为本机 Qt 的 `lib/cmake/Qt6`，执行：

```powershell
cmake -S experiments/workbench -B build/webrtc/workbench-checks -G Ninja -DQt6_DIR=D:/QT4.9.0/6.9.0/msvc2022_64/lib/cmake/Qt6
cmake --build build/webrtc/workbench-checks
.\build\webrtc\workbench-checks\smartmeet_paths_check.exe
```

运行前将 Qt `bin` 加入 `PATH`。检查配置覆盖、D 盘默认、有效的上次目录、失效目录回退及相对目录拒绝；设置与临时文件隔离在 D 盘测试目录，不修改用户注册表。

2026-11-28：两个主程序 Debug 构建通过；导航、路径单测、真实音视频重入通过，正常及紧凑窗口截图已检查。这不代替 RNNoise 等既有功能完整回归；长稳、弱网与网络策略调优留到 D7 云端。
