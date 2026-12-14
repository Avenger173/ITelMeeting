# 登录恢复验证

使用 MSVC x64、Qt 6 Widgets/Network/WebSockets/Test 配置本目录，构建到 `build/webrtc/login-checks`；以原生 Windows 平台运行 `smartmeet_login_check.exe`。建议开启 `QT_FATAL_WARNINGS=1`，临时加密文件只写入构建目录，测试后清理，不读取 D 盘真实账号目录。

覆盖 DPAPI 存取/篡改/端点隔离、不落盘明文密码或凭证、普通退出保留、恢复请求不携带密码、并发重复登录拒绝后保留缓存、断线重连、主动注销和失效凭证清理。协议、90天边界与服务器验证见 [账号说明](../../docs/development/account-login.md)。
