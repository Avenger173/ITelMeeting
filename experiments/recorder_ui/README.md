# 共享记录器与转写归档检查

本轮范围：主持人开关、独立托管、转写入库与本场补取；不包括逐字字幕、会后浏览、纪要或 Agent。

## 复测

项目根目录执行，要求 Ubuntu Go/SFU 在线、记录器已启用、本机已安装语音服务测试依赖。

```powershell
.\pythonMeetingService\.venv\Scripts\python.exe -X utf8 .\experiments\meeting_asr\check_manager.py --mode host-stop
.\pythonMeetingService\.venv\Scripts\python.exe -X utf8 .\experiments\meeting_asr\check_manager.py --mode parent-loss
.\pythonMeetingService\.venv\Scripts\python.exe -X utf8 .\experiments\meeting_asr\check_transcript.py
powershell -NoProfile -ExecutionPolicy Bypass -File .\experiments\recorder_ui\check_ui.ps1
```

- 管理器联调：使用自己的 `18082` 服务和官方语音样本，验证真实音轨、ASR、发起人离会继续、主持人停止及服务异常退出回收。不用麦克风或摄像头。
- 协议检查：模拟已授权记录器写入 106 条记录，验证幂等/冲突、服务端成员身份、缺口、固定上界分页和重入补取；此项不替代真实语音识别检查。
- 界面检查：临时账号及官方语音样本，确认启停/再开、真实 ASR 展示、返回首页后继续、重入补取、普通成员权限与干净退出；只控制自己启动的进程，恢复账号记忆项。截图与日志在 D 盘 `build/webrtc`。
- 检查会注册 `rtc_smoke_随机值a/b` 测试账号。完成后先在 Ubuntu 运行 `verify_transcripts.py` 核对 MySQL 序号与聊天隔离，加 `--cleanup` 只删除严格命名的本轮测试记录；再用 `verify_server.py` 核对无遗留记录器并清理其余测试账号/事件。不删真实数据，不输出识别正文。
- UI 检查依赖 Windows UI Automation、系统 Python 的 Pillow 及已构建的 `build/webrtc/qt-main-debug/SmartMeet.exe`。修改登录偏好的界面检查请串行执行；`18082` 已占用会直接退出。

## Qt 控制器单测

用 MSVC x64 环境配置本目录 CMake 工程，指定 Qt6 的 `CMAKE_PREFIX_PATH`，Debug 构建后运行 `smartmeet_recorder_check.exe`（Qt bin 加入 PATH）。覆盖授权、迟到响应、本机地址约束、HTTP 失败按 `run_id` 回收以及启动成功不能冒报媒体已连接。

Go 单测补充旧任务回收不得误停新任务；Python `tests/test_manager.py` 覆盖容量、幂等启动、托管退出、心跳、端点约束和不回显凭据。

2026-11-30：Go/race/vet、Python 25 项测试、Qt 分页客户端 7 项测试和两套 Debug 构建通过。真实托管 ASR 入库、主持人停止/管理器异常退出、106 条协议分页及 UI 展示/重入补取通过；用户联合测试待进行。这是短时本地检查，不是长稳、弱网或多人识别准确率验收。
