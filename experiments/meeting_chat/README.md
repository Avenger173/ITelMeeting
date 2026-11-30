# 共享聊天记录验证

## Go 与 Qt 单测

在 `golangSignaling` 执行 `go test ./...`、`go test -race ./...`、`go vet ./...`；Windows race 检查需要 C 编译器。

在 MSVC 开发环境构建 Qt 检查：

```powershell
cmake -S experiments/meeting_chat -B build/webrtc/meeting-chat-checks -G Ninja -DQt6_DIR=D:/QT4.9.0/6.9.0/msvc2022_64/lib/cmake/Qt6
cmake --build build/webrtc/meeting-chat-checks
.\build\webrtc\meeting-chat-checks\smartmeet_chat_check.exe
```

运行前把 Qt `bin` 加入 `PATH`。覆盖固定上界分页、实时消息交错、断开/重连游标、旧回包、缺口、不完整页和缓存上限后的补取。Go 覆盖保存失败不广播、并发序号、幂等冲突、中文字符与访问权限。

## 本地真实链路

Ubuntu 的 MySQL/Go 服务必须已升级；默认仍是 `ws://192.168.16.132:9001`。需要 Python `websocket-client`；UI 检查还需要已构建客户端、Windows UI Automation 和 Pillow。

```powershell
python -X utf8 experiments/meeting_chat/check_chat.py
powershell -NoProfile -ExecutionPolicy Bypass -File .\experiments\meeting_chat\check_ui.ps1
```

使用随机 `rtc_smoke_<8位hex>a/b` 账号及 `chat_smoke_<8位hex>` 房间。先发送 105 条，再验证迟到补看、查询期间新消息、分页、重入与跨场次拒绝。UI 检查会恢复记住账号设置，截图写入 D 盘 `build/webrtc/chat-history-ui.png`，不打开采集设备。

所有测试连接关闭后，可在 Ubuntu 将 `verify_database.py` 以 root 运行：它只验证并清理上述严格命名的测试数据，保留其他账号与记录；不要在测试仍运行时清理。可先重启 Go，再运行它检查归档仍存在。该脚本依赖本地 root 的 MySQL socket 认证，不读取或输出业务密码。

2026-11-28 本地协议和 Qt UI 联调通过，105 条历史每条显示一次，重新进入及手动同步均不重复；客户端正常退出。这是功能验证，不代替云端长稳或弱网验收。
