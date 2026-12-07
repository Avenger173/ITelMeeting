# 工作台验证（D3）

首页提供账号、入会大厅、会议记录和本地录制目录；会议窗口按需创建，账号和媒体会话解耦，不提供尚未实现的模块下载/卸载。

账号现为左下角圆形入口与小型弹窗，卡片不再按窗口高度强行拉伸。布局参考 [Fluent 对话框](https://fluent2.microsoft.design/components/web/react/core/dialog/usage)、[头像](https://fluent2.microsoft.design/components/web/react/core/avatar/usage) 与 [间距规范](https://fluent2.microsoft.design/layout)，使用 Qt 原生绘制，不引入 Web 前端或第三方头像网站。

## 本机复测

在项目根目录执行；需要已构建的 Qt RTC Debug 程序、Windows UI Automation、Python 与 Pillow：

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\experiments\workbench\check_workspace.ps1
```

需要本地 Ubuntu 在线。使用随机合成账号检查启动登录、自定会议码、窗口并存、档案复用、离会保留登录、重新建会、邀请转交和正常退出；不自动开启采集、不调用收费模型。截图在 `build/webrtc/workspace-*.png`，仅控制自己启动的进程。完成后按输出的准确用户名/房间清理本次测试数据，不批量删除历史测试或真实账号。

头像联调：执行 `pythonMeetingService/.venv/Scripts/python.exe -X utf8 experiments/workbench/check_profiles.py`。使用两个随机账号和合成 PNG，验证预设、照片、共同参会后查询与跨端更新、无关账号拒绝、重新登录恢复；不使用真实照片或调用模型。清理输出的两个准确账号时，应同时删除其 `user_profiles` 及仅由这些测试成员参与的会议数据。

Qt 助手检查含圆形透明边界、6 款预设、照片缩放、文档安全资源及身份展示；Go 含头像格式/尺寸拒绝、不可伪造修改他人头像；显式本地 MySQL 的 `TestProfilesMySQL` 验证共同参会权限、撤销与持久化。头像更新不会改变聊天/转写正文或参会身份。

`check_navigation.ps1` 是旧的会中登录流程检查，不用于当前工作台；真实设备采集、双端互看、会控与 AI 内容仍需另行回归。脚本不注册系统 URL 协议；系统唤起由个人页面显式启用，自动化仅检查命令行邀请转交。

## 目录单测

在 MSVC 开发环境中构建，设置 `Qt6_DIR` 为本机 Qt 的 `lib/cmake/Qt6`，执行：

```powershell
cmake -S experiments/workbench -B build/webrtc/workbench-checks -G Ninja -DQt6_DIR=D:/QT4.9.0/6.9.0/msvc2022_64/lib/cmake/Qt6
cmake --build build/webrtc/workbench-checks
.\build\webrtc\workbench-checks\smartmeet_paths_check.exe
```

运行前将 Qt `bin` 加入 `PATH`。检查配置覆盖、D 盘默认、有效的上次目录、失效目录回退及相对目录拒绝；设置与临时文件隔离在 D 盘测试目录，不修改用户注册表。

2026-11-28：两个主程序 Debug 构建通过；导航、路径单测、真实音视频重入通过，正常及紧凑窗口截图已检查。这不代替 RNNoise 等既有功能完整回归；长稳、弱网与网络策略调优留到 D7 云端。
