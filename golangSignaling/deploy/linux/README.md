# 本地 Ubuntu 信令部署

适用：Ubuntu 22.04 x86_64。先恢复 Go 信令与 MySQL，WebRTC SFU 在后续单独部署。安装器使用预编译程序，虚拟机运行服务不需要安装 Go。

## 1. 部署包

将以下文件放在同一目录，当前测试目录为 `/home/user/smartmeet-deploy`：

- `signalserver`：从当前源码编译的 Linux amd64 程序。
- `install_local.py`：本目录安装器。
- `smartmeet-go-signal.service`：本目录 systemd 模板。
- `SHA256SUMS`：前三个文件的 SHA-256，每行格式为 `摘要  文件名`。

源码编译需要匹配 `go.mod` 的 Go 工具链；当前构建使用 Go 1.26.1、`CGO_ENABLED=0`、`GOOS=linux`、`GOARCH=amd64`。源码目录中的构建命令为：

```bash
CGO_ENABLED=0 GOOS=linux GOARCH=amd64 go build -mod=readonly -trimpath -buildvcs=false -o signalserver ./cmd/signalserver
```

实际配置由安装器在虚拟机内生成，不打包开发电脑的 `signalserver.ini` 或其他凭据。

仅在开发电脑直接启动 Go 时，先复制仓库的 `signalserver.example.ini` 为本机 `signalserver.ini`，填写数据库参数；后者已加入 Git 忽略。示例默认关闭 RTC，启用前须配置本机私有凭据；已有运行配置不要覆盖。

## 2. 检查与安装

在 Ubuntu 终端执行：

```bash
python3 /home/user/smartmeet-deploy/install_local.py --check
sudo python3 /home/user/smartmeet-deploy/install_local.py
```

安装器使用 [Ubuntu 官方 MySQL 包](https://ubuntu.com/server/docs/how-to/databases/install-mysql/)，创建 `smartmeet` 库与本机业务账号，随机密码只写入服务器配置；已有受管理配置复用密码，遇到其他配置或已有同名账号时停止并保留现状。

程序安装到 `/opt/smartmeet/golangSignaling`，由独立系统账号 `smartmeet` 运行。服务统一监听 `9001`；`users`、`meeting_events` 及 D4 的 `meeting_sessions`、`meeting_chat_messages` 由 Go 启动时自动创建，不删除已有数据。此部署不包含历史云端数据。

`users.user` 使用完整列的唯一约束。旧表缺失约束时，Go 启动会补建；若已有重复账号则报错停止，保留账号数据供人工处理，避免重复注册后登录结果不确定。

账号头像由启动时自动创建的 `user_profiles` 保存，升级前备份整个数据库，迁移时不要遗漏该表。认证 WebSocket 支持 `profile_get`（`users` 最多8人，只返回本人或共同参会且未撤权成员）、`profile_set`（`request_id` 与 `avatar`，仅修改认证本人）。`avatar` 为 `preset:0`–`preset:5` 或 `png:<base64>`；PNG 必须96×96且解码后不超过48KiB，服务端重新编码，拒绝 URL、SVG、路径与额外身份字段。成功返回 `profiles` / `profile_saved`，失败 `profile_error`；更新广播仅发给有权查看的在线成员，不混入公开聊天或转写。

## 3. 验证与管理

```bash
systemctl status smartmeet-go-signal --no-pager
sudo journalctl -u smartmeet-go-signal -n 50 --no-pager
sudo mysql -e 'SHOW TABLES FROM smartmeet;'
```

客户端信令地址使用 `ws://虚拟机IP:9001`。`/healthz` 仅检查 HTTP 服务可响应；完整验收还需验证 WebSocket 登录、入会与记录写库。当前本地媒体为 WebRTC + LiveKit，见 [接入说明](../../../rtc/README.md)；信令部署成功不能单独证明媒体可用。

## 4. 本轮验证记录

部署更新可用本目录 `deploy_recorder.py --binary <Linux程序> --sha256 <摘要>`：需在 Ubuntu 以 sudo 运行，核对二进制后保留私有配置，仅启用 `rtc.recorder_enabled`，在服务器本机保存受限备份；启动失败会回滚程序与配置。不要上传开发电脑的数据库/SFU 密钥。2026-11-30：D4 主持人控制、转写入库与本场补取已由用户确认通过；D5 只读会议工具已部署，真实 Go/MySQL 的受控模型联调通过，实际模型问答待用户测试。

2026-11-26，本地 Ubuntu 22.04.5 / x86_64：

- 信令：`ws://192.168.16.132:9001`；MySQL：8.0.46，仅本机监听。
- Go/MySQL 均为 `enabled`、`active`；Go 使用独立系统账号 `smartmeet`。
- Windows 双客户端协议测试通过：注册、错误密码拒绝、登录、未登录入会拒绝、成员/主持状态、聊天、发布/共享/音视频状态及离会。
- MySQL 核对 12 条状态事件，重复账号注册被拒绝；旧表唯一约束补建及再次重启通过。
- 临时测试账号和事件已清理；SFU 与 Qt 完整音视频会议留待后续验证。

2026-11-28：本地已升级共享聊天记录版本，保留服务器私有配置及原有用户。MySQL 先保存再广播、独立场次、分页补取与 Qt 迟到/重入去重已联调通过；ASR 和 Agent 工具尚未接入。[D4 记录说明](../../../docs/D4_共享会议记录.md)
