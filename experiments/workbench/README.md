# 工作台与会场验证（D3 / UI-1 / UI-2 / UI-4）

首页提供账号、入会大厅、会议记录和本地录制目录；会议窗口按需创建，账号和媒体会话解耦，不提供尚未实现的模块下载/卸载。

工作台和账号弹窗采用[桌面端设计规范](../../docs/development/desktop-ui-design.md)，使用 Qt 原生控件。首页支持宽侧栏、图标栏和窄窗菜单；创建会议与加入会议分开确认。

## 会场离线检查

在 MSVC 开发环境、项目根目录执行。使用独立的构建目录，测试入口代替客户端入口，不要在发布构建中启用。依赖与客户端相同，另需 Qt Test，运行时将 Qt、OpenCV 和 FFmpeg 的 `bin` 加入 `PATH`。

```powershell
cmake -S . -B build/webrtc/meeting-checks -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_PREFIX_PATH=D:/QT4.9.0/6.9.0/msvc2022_64 -DSMARTMEET_MEETING_UI_CHECK=ON
cmake --build build/webrtc/meeting-checks --parallel 3
Push-Location build/webrtc/meeting-checks
try { .\smartmeet_meeting_check.exe -o result.txt,txt | Out-Null; Get-Content result.txt } finally { Pop-Location }
```

用合成成员和幻灯片检查 1/2/6 人布局、观看与发布状态、静音与视频开关、公开/私人发送提示、聚焦与 Esc、成员离开、协作侧栏和窄窗停止操作。截图输出到当前测试目录的 `ui2-*.png`。不登录、不打开采集设备、不连接真实媒体或模型。

双端复测仍需人工进行：A 开启音视频，B 仅观看；检查 A 的美颜、静音、摄像头与共享切换，B 聚焦、退出全屏和重新加入。确认录制文件可回放、共享转写有授权提示、私人问题不出现在另一端。

## 弹窗与共享检查

运行本页的会场和工作台两个离线界面测试，查看各自目录的 `ui4-*.png`。会场覆盖搜索、同名窗口、空结果、切换取消、失效来源不回退、菜单、文件提示与窄窗暂停状态。工作台覆盖默认取消、明确确认、Esc 关闭与深浅色。离线测试不采集真实桌面。

双端另测：用无敏感信息的测试窗口共享，最小化或关闭该窗口。A 应显示「共享暂停」，B 不应看到整屏或摄像头。恢复窗口并重新选择，验证画面恢复；主动停止共享后才返回摄像头。编辑纪要后尝试切换场次、退出账号或退出软件，取消丢弃后应保留草稿。

## 本机复测

在项目根目录执行；需要已构建的 Qt RTC Debug 程序、Windows UI Automation、Python 与 Pillow：

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\experiments\workbench\check_workspace.ps1
```

需要本地 Ubuntu 在线。使用随机合成账号检查启动登录、自定会议码、窗口并存、档案复用、离会保留登录、重新建会、邀请转交和正常退出；不自动开启采集、不调用收费模型。截图在 `build/webrtc/workspace-*.png`，仅控制自己启动的进程。完成后按输出的准确用户名/房间清理本次测试数据，不批量删除历史测试或真实账号。

头像联调：执行 `pythonMeetingService/.venv/Scripts/python.exe -X utf8 experiments/workbench/check_profiles.py`。使用两个随机账号和合成 PNG，验证预设、照片、共同参会后查询与跨端更新、无关账号拒绝、重新登录恢复；不使用真实照片或调用模型。清理输出的两个准确账号时，应同时删除其 `user_profiles` 及仅由这些测试成员参与的会议数据。

Qt 助手检查含圆形透明边界、6 款预设、照片缩放、文档安全资源及身份展示；Go 含头像格式/尺寸拒绝、不可伪造修改他人头像；显式本地 MySQL 的 `TestProfilesMySQL` 验证共同参会权限、撤销与持久化。头像更新不会改变聊天/转写正文或参会身份。

`check_navigation.ps1` 是旧的会中登录流程检查，不用于当前工作台；真实设备采集、双端互看、会控与 AI 内容仍需另行回归。脚本不注册系统 URL 协议；系统唤起由个人页面显式启用，自动化仅检查命令行邀请转交。

## 离线界面和目录检查

在 MSVC 开发环境中构建，设置 `Qt6_DIR` 为本机 Qt 的 `lib/cmake/Qt6`，执行：

```powershell
cmake -S experiments/workbench -B build/webrtc/workbench-checks -G Ninja -DQt6_DIR=D:/QT4.9.0/6.9.0/msvc2022_64/lib/cmake/Qt6
cmake --build build/webrtc/workbench-checks
Push-Location build/webrtc/workbench-checks
.\smartmeet_paths_check.exe
.\smartmeet_workspace_check.exe
Pop-Location
```

运行前将 Qt `bin` 加入 `PATH`。检查配置覆盖、D 盘默认、有效的上次目录、失效目录回退及相对目录拒绝；设置与临时文件隔离在 D 盘测试目录，不修改用户注册表。

界面检查使用合成账号与场次，不联网、不启用摄像头。覆盖明暗、1280×720 到 480×340、放大字体、邀请确认、创建与返回、切换账号清理、同码不同场次及头像换行。截图为当前测试目录的 `ui1-*.png`。档案选中和刷新另见 [Qt 会议助手测试](../meeting_agent/README.md)。软件缩放检查不替代真实双屏、高对比模式和读屏验收。

2026-11-28：两个主程序 Debug 构建通过；导航、路径单测、真实音视频重入通过，正常及紧凑窗口截图已检查。这不代替 RNNoise 等既有功能完整回归；长稳、弱网与网络策略调优留到 D7 云端。
