# 本地 LiveKit SFU

用途：验证 Windows 原生 C++ 客户端与 Ubuntu 虚拟机的 WebRTC 链路，后续供 Qt 会议模块接入。Go 继续负责账号、房间业务、聊天、白板和 MySQL；RTC 媒体连接由 LiveKit SDK 处理。

## 1. 版本与入口

版本、官方下载地址和 SHA-256 见 [versions.json](./versions.json)：服务端 `1.13.11`，Windows C++ SDK `1.13.1`。下载包与 DLL 放在忽略的 `build/webrtc` 下。

| 本地入口 | 用途 |
|---|---|
| `ws://192.168.16.132:9001` | Go 业务信令 |
| `ws://192.168.16.132:7880` | Go 媒体准入 → LiveKit SDK 信令 |
| `http://127.0.0.1:7885` | 仅虚拟机本机：LiveKit HTTP / 管理 API |
| TCP `7881` | ICE TCP 回退入口 |
| UDP `7882` | 当前配置的 ICE UDP 单端口 |

端口规则参考 [官方说明](https://docs.livekit.io/transport/self-hosting/ports-firewall/)。当前部署用于同机 Windows 与 VMware NAT 网络；云端 TLS、TURN 和受限网络回退另行验证。

## 2. 安装与管理

将本目录脚本、unit、版本文件，以及版本文件指定的 Linux 发布压缩包放到 Ubuntu 的 `/home/user/smartmeet-livekit`，执行：

```bash
python3 /home/user/smartmeet-livekit/install_local.py --node-ip 192.168.16.132 --check
sudo python3 /home/user/smartmeet-livekit/install_local.py --node-ip 192.168.16.132
sudo python3 /home/user/smartmeet-livekit/configure_signaling.py
sudo systemctl restart smartmeet-go-signal
systemctl status smartmeet-livekit --no-pager
```

先部署支持媒体准入的 Go 程序及 MySQL，再执行上述命令。安装器校验官方包、保留 LICENSE、生成私有密钥，并使用独立系统账号 `smartmeet-livekit` 托管服务。配置在 `/etc/smartmeet-livekit/livekit.yaml`（JSON 形式的 YAML 子集，权限 `0640`），程序在 `/opt/smartmeet/livekit`。新安装的 SFU HTTP 默认仅本机 `7885`；重复安装保留已有凭据及受支持的监听布局。

部署包需包含 `wait_for_address.py`。systemd 启动前会等待配置中的本地 ICE 地址可绑定，超时后按失败策略重试。这样虚拟机先开、Windows VMware DHCP 后恢复时，SFU 不会在地址尚未分配时直接启动。

虚拟机 IP 变化时需同步配置的 `rtc.node_ip` 与连接地址，然后重启服务；不能仅修改客户端 URL。

## 3. 业务令牌与媒体准入

Qt 通过认证且已入房的 Go 会话获取 5 分钟令牌，API secret 仅留 Linux。`configure_signaling.py` 在服务器内部复用 SFU 密钥、保留数据库配置；检测到内部 `7885` 布局时启用 Go `7880` 准入。协议见 [Qt RTC 接入](../../rtc/README.md)。

旧部署仍由 SFU 直接监听 `7880` 时，**先更新 Go 二进制**，再执行一次迁移：

```bash
sudo python3 /home/user/smartmeet-livekit/enable_admission.py --check
sudo python3 /home/user/smartmeet-livekit/enable_admission.py
ss -lnt
ss -lnu
```

脚本保留原有密钥、数据库和 ICE 配置；备份写在原配置旁的 `.before-admission` 文件，权限不放宽。切换会短暂重启 Go/SFU，客户端需重新入会；健康检查失败会恢复原配置。当前本地虚拟机已完成迁移，无需再次执行。客户端地址仍为 `9001/7880`。

公开入口只代理 SDK 的 `/rtc`、`/rtc/validate` 及 v1 路径；拒绝无有效业务会话、离会、被踢或旧入房会话的令牌，管理 API 不对客户端转发。Go 的管理调用直接使用本机 `7885`。`7880/healthz` 只证明入口在运行，媒体验收仍需检查 UDP 和真实收发。迁往云端时还需 TLS/TURN 与公网验证。

早期独立原型的令牌工具：

```bash
sudo python3 /home/user/smartmeet-livekit/mint_probe_tokens.py
```

此工具是 [独立 C++ 原型](../../experiments/webrtc_cpp/README.md) 的历史测试资产，生成的身份没有 Go 入房会话，**无法通过当前 `7880` 准入**。日常验证改用 [Qt 联调测试](../../experiments/qt_rtc/README.md)，不要为旧工具公开内部端口。

## 4. 本地验证状态

2026-11-26：SFU 已启用开机启动，Windows 到 `7880` 的连接通过；两个独立 C++17 Release 进程完成 VP8/H.264 与 PCM 的双向传输，并核对了实际 UDP 收发。详细计数见 [原型结果](../../experiments/webrtc_cpp/README.md#3-本轮结果)。Go 令牌及 Qt Debug/Release 桥接收发、重入验证见 [Qt 联调记录](../../experiments/qt_rtc/README.md)；设备与长稳仍待验收。

2026-11-27：复现业务服务可用但 RTC `wait_pc_connection timed out`；SFU 虽为 `active`，未监听 `7882/UDP`。网卡地址恢复后重启 SFU，端口恢复且双向合成音视频测试通过。已部署上述启动地址检查；检查服务状态时同时核对 `ss -lnu` 的媒体端口，不能仅用 `7880` HTTP 成功判定 RTC 正常。

同日已部署 Go 媒体准入：内部 HTTP 仅监听 `127.0.0.1:7885`，ICE TCP/UDP 保持原端口；正常媒体及重入通过，踢出后的旧令牌重放被拒绝（403、0 帧），离会再入也不能复用上一业务会话的令牌。HTTP 反例及客户端直连内部端口的检查通过。完整 D2 长稳与弱网验收尚未完成。
