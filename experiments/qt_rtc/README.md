# Qt Debug / RTC Release 联调测试

此测试只发送合成图像与正弦 PCM，不打开摄像头、麦克风或扬声器。需要已启用 RTC 的 Go/MySQL/LiveKit 本地服务。

在 MSVC x64 开发终端，先按 [RTC 构建说明](../../rtc/README.md) 构建桥接 DLL，再执行：

```powershell
cmake -S experiments/qt_rtc -B build/webrtc/qt-smoke -G Ninja `
  -DCMAKE_BUILD_TYPE=Debug -DCMAKE_PREFIX_PATH=D:/QT4.9.0/6.9.0/msvc2022_64 `
  -DSMARTMEET_RTC_DLL_DIR=D:/QTcoding/SmartMeet/build/webrtc/bridge
cmake --build build/webrtc/qt-smoke -j 2
$env:PATH="D:\QT4.9.0\6.9.0\msvc2022_64\bin;$env:PATH"
$env:QT_FORCE_STDERR_LOGGING="1"
build/webrtc/qt-smoke/smartmeet_qt_rtc_smoke.exe
python experiments/qt_rtc/check_signaling.py
```

Qt/FFmpeg/桥接 DLL 路径按本机调整。业务地址默认 `ws://192.168.16.132:9001`，可用 `SMARTMEET_SIGNAL_URL` 覆盖。Python 鉴权测试需要 `websocket-client`。

单机单摄像头对应的“A 发布、B 只接收”验证模式：先设置 `$env:SMARTMEET_RTC_RECEIVER_ONLY="1"` 再运行同一测试程序。此模式断言 B 有连续有效音视频、离会重入后继续接收，A 未收到自己的媒体，B 始终未发布；仍不使用任何物理采集设备。

先入会、后开启音视频：清除其他模式变量后，分别设置 `SMARTMEET_RTC_DELAY_PUBLISH=1` 或 `SMARTMEET_RTC_REVERSE_PUBLISH=1`，每次运行同一测试程序。前者由后入会的 B 延迟发布，后者由先入会的 A 延迟发布；均检查双方收帧、PCM、重入后恢复及 Go `members.pub` 与真实发布状态一致。2026-11-27 两种顺序均退出码 0，无无效帧，发布快照一致。

踢人模式：清除 `SMARTMEET_RTC_RECEIVER_ONLY`，设置 `$env:SMARTMEET_RTC_KICK_TEST="1"` 后运行。目标故意忽略 `ctrl`，验证 SFU 强制断开及帧停止、普通成员越权拒绝、被踢账号业务重入拒绝。然后绕过业务申请流程向公开 RTC 入口重放旧 JWT；必须连接失败且收帧为 0 才通过。

2026-11-27 结果：部署媒体准入后，五项踢人检查均为 true；旧 JWT 重放收到 403，`attempted/denied/accepted/frames` 为 `true/true/false/0`，退出码 0。部署前曾复现旧 JWT 收到 267 帧，当前断言已改为必须拒绝。管理 API、失败回滚、角色权限、代理连接取消和并发状态另有 Go 单元测试及 race 检查。

`check_signaling.py` 同时验证正常令牌可通过 `/rtc/validate`、无令牌 401、离会及重新入房后旧令牌 403、管理路由 404，以及客户端无法直连内部 `7885`。它会新增临时账号，不打印令牌。

该脚本也检查重复登录返回 `account_in_use`、原端仍能获取并使用令牌、原连接断开后新端能登录；重复入房不会使当前媒体令牌失效。Go 单元测试使用并发请求验证同时登录只产生一个账号所有者，race 检查通过。

Go 心跳测试覆盖无响应连接超时、正常 Pong 保活。`SMARTMEET_RTC_TEST_SECONDS` 可将 Qt 合成测试延长为 22～1800 秒（默认 22），用于跨过心跳超时窗口或后续长稳检查；合成媒体不能替代实际设备的长稳验收。

2026-11-27 心跳联调：50 秒双向收发，A/B 分别收到 1428/1365 视频帧，无无效帧，发布快照一致，退出码 0；另通过真实主窗口登录、摄像头/麦克风采集后关闭，以及连续启动两个独立主窗口再关闭的退出检查。

媒体准入联调中修复了退出等待问题：整房销毁直接断开 SDK 房间，再回收本地轨道，避免在已失去准入时等待逐轨道注销的网络确认。双向收发、重入和退出已重新通过；SDK 偶见的 FFI handle 提示仍单独保留。

测试覆盖：真实注册/登录、已认证入房、取得受限令牌、双方发布/接收；B 延迟加入，A 静音并恢复，B 退出后重新入会，两端重复退出。检查前后阶段的有效视频帧、PCM 样本、音频能量和退出码；音频经过 44.1k→48k→44.1k 有状态重采样。

会控模式：清除其他模式变量，设置 `SMARTMEET_RTC_CONTROL_TEST=1`，运行 29 秒。B 忽略静音和关闭视频的 `ctrl`，验证 SFU 执行生效；随后模拟客户端采用关闭状态，再处理恢复请求并回报开关。检查越权拒绝、四项回执、成员状态与实际媒体恢复。2026-11-28：静音观测窗口音频能量为 0、视频仍增加 59 帧；视频关闭窗口新帧为 0、音频仍有 132300 样本；六项断言全通过、退出码 0。该测试验证现有轨道会控，不证明禁止客户端自行解禁或重新发布。

角色/共享模式：设置 `SMARTMEET_RTC_ROOM_CONTROL_TEST=1` 单独运行 31 秒。B 先忽略停止共享请求，确认超时且共享内容/标记保持；再模拟切换输入并确认，检查接收端颜色恢复、共享标记清除，以及转移主持人、设置/取消联席和旧权限失效。2026-11-28 三组断言通过，双方收到 865/866 视频帧，退出码 0。输入为合成色块；真实采集源确认另见 [采集测试](../capture_source/README.md)。

`python experiments/qt_rtc/check_room_controls.py` 使用三个临时账号，验证联席继任、错误/迟到确认、请求超时与目标离会等协议行为。Go 单元测试与 race 检查同时覆盖对应状态转换。

2026-11-26 一轮 22 秒结果：A 视频 583 帧、PCM 862123 样本；B 视频 524 帧、PCM 867415 样本；无无效帧，退出码 0。鉴权测试拒绝未登录、未入房、身份冒用、跨房间及离会后的请求。测试期间修复 Debug 运行库中 `std::async` 退出崩溃，回收改用 Qt 线程。

每轮会打印新建的 `rtc_smoke_<随机值>a/b` 临时账号，写入测试房间事件；测试后可由数据库管理员按打印的精确账号删除测试数据。禁止清空真实用户或整张表。SDK 偶见退出时 unknown FFI handle 提示；仍需继续排查，不将短时合成测试视为设备或长稳验收。
