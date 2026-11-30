# Qt RTC 接入（本地功能验证通过）

链路：`Qt 认证并入房 → Go 签发短期令牌 → LiveKit 发布/订阅视频与音频`。Go 业务端口仍是 **9001**；SFU 使用 **7880、7881/TCP、7882/UDP**，不是把信令改回 9002。

## 构建与运行

1. SDK 固定为 Windows x64 **1.13.1**，下载地址及 SHA256 见 [版本清单](../deploy/livekit/versions.json)，解压至 `build/webrtc/sdk/1.13.1/`。
2. 在 Qt Creator 的 CMake 配置中添加 `SMARTMEET_ENABLE_RTC=ON`。SDK 路径不同则设置 `SMARTMEET_LIVEKIT_SDK_ROOT`。
3. Qt 可继续用 Debug；CMake 单独以 Release 构建 `native/` 桥接 DLL，自动复制它与 LiveKit 的两个 DLL。两边只交换 C 函数、数值和借用缓冲，避免跨运行库传递 STL/Qt 对象。
4. 在实际生效的 ini 的 `[profile.local]` 中设置 `signal_url=ws://192.168.16.132:9001`、`media_transport=webrtc`，并在 `[network]` 设置 `active_profile=local`。其他美颜、背景、降噪配置可保留。也可用 `SMARTMEET_CONFIG` 指向 [最小配置](./smartmeet.local.ini)。

本轮验证构建目录为 `build/webrtc/qt-main-debug`；原有 Debug 目录及用户 ini 保留。`media_transport=rtmp` 使用原链路；没有自动静默降级，便于区分问题所在。

本机现有环境可在项目根目录执行：

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\rtc\run-local.ps1
```

脚本加载最小本地配置，通过 Python 标准库独立启动 GUI 并隔离继承句柄，打印程序路径、PID 和本次日志位置后返回终端。即使调用方捕获输出，也不会因窗口存活而一直等待。需要看日志可使用 `Get-Content <打印出的日志路径> -Wait`；希望等到窗口关闭再返回，添加 `-Wait`。源码变更时显示构建进度，构建成功才启动；并发构建会提示等待，需重编译时先关闭同目录旧窗口。`-Build` 可手动触发构建。不覆盖原 ini，日志均写入 D 盘项目的 `build/webrtc/logs`。本机复测无编译时约 2.5 秒返回；窗口初始化仍需额外时间。

启动后先显示工作台，点击“进入会议”再登录入房。会议菜单“返回首页”（`Alt+Home`）或关闭会议窗口会停止会议、释放设备和连接，再显示首页；之后可重新进入会议。关闭首页退出软件。首页“本地录制”打开与录制保存共用的目录，默认在 D 盘；尚未实现模块下载/卸载。导航及真实媒体发布后返回、重入测试见 [工作台测试](../experiments/workbench/README.md)。

2026-11-27 修复构建依赖：本机 MSVC 仅安装中文语言资源，`/showIncludes` 的编码与 Ninja 前缀不匹配，曾导致依赖数为 0、头文件更新后仍混用旧对象文件，出现发布状态错误和退出堆断言。现在由 `cmake/SmartMeetMsvcDeps.cmake` 与标准库 Python 启动器统一依赖前缀，主程序、桥接及 Qt 测试构建共用；需要 Python 3。两个主程序 Debug 目录均重新构建，已检查修改 `mainwindow.h` 会触发相关源文件重编译。无入会关闭及真实采集后关闭已复测。

同账号策略：整个 Go 服务内一个账号同时只允许一个已认证业务连接；后登录端收到 `account_in_use`，先登录端继续会议，不执行互相顶号。原连接关闭后可重登；服务端每 15 秒发送 WebSocket 控制帧心跳，45 秒未收到响应或有效消息后清理旧连接，释放占用及媒体准入。Qt 自动响应控制帧，无需另加界面操作。同一连接重复加入同一房间按幂等处理，不更换 RTC 入房会话。单机多开请使用不同账号。

## 日常开机

Ubuntu 保持运行即可：MySQL、Go 信令、LiveKit 都已设置 systemd 自启。Ubuntu 中执行 `systemctl is-active mysql smartmeet-go-signal smartmeet-livekit`，正常应输出三行 `active`；确实未启动时执行 `sudo systemctl start mysql smartmeet-go-signal smartmeet-livekit`。

若 Windows 重启后 VMware 网络不可达，在**管理员 PowerShell**执行一次：

```powershell
powershell -ExecutionPolicy Bypass -File D:\QTcoding\SmartMeet\deploy\windows\start-local-network.ps1
```

它会启动 VMware NAT/DHCP 并设为自动启动，必要时重新获取 VMnet8 地址。2026-11-27 重启后已确认虚拟机仍为 `192.168.16.132`，三个 Linux 服务均自启成功；本次故障是 Windows VMware 服务停止且客户端误选旧云端。

根目录 `smartmeet.ini` 现默认 `local + webrtc`，常用 Qt Debug 构建已启用 RTC。每次构建都会同步根目录 ini，即使没有重新链接 exe；日志会打印实际配置路径、profile 和媒体模式。应看到 `部署配置已加载：local | 信令=ws://192.168.16.132:9001 | 媒体=WebRTC`。`cloud` 中的旧地址仅作历史配置保留。

只有一台电脑时：两个客户端用不同账号加入同一房间，A 点击“开始会议”发布摄像头和麦克风，B 仅登录入房即可接收，无需点击“开始会议”。戴耳机测试。接收端启动只枚举摄像头元数据，不主动打开摄像头；单个设备仍只由 A 采集。

录制前会弹出保存位置选择框，默认 `D:\SmartMeetData\Recordings`（ini 的 `recording/directory`），并记住上次选择的目录。配置目录不可用时提示错误，不自动改存 C 盘。停止录制显示完整路径和“打开所在文件夹”；结束会议也会收尾录制。旧版录制使用工作目录，已有文件保留原位。

若信令登录成功却没有“RTC 媒体连接成功”，先检查 SFU/ICE，而非反复打开摄像头。2026-11-27 曾出现 SFU 在虚拟机网络未就绪时启动、未监听 UDP 的情况，已补启动地址检查。当前端口和服务均恢复；见 [服务端排查记录](../deploy/livekit/README.md#4-本地验证状态)。

## 服务端令牌

Go 的私有 `signalserver.ini` 添加 `[rtc]`：`enabled=true`、`url`、`api_key`、`api_secret`、`ttl_seconds=300`。密钥仅留 Linux，也可通过 `SMARTMEET_RTC_API_KEY/SECRET` 注入。本地已部署的 SFU 可用 [配置脚本](../deploy/livekit/configure_signaling.py) 在 Linux 内部读取密钥并配置 Go，随后重启 Go 服务。

- 请求：`{"type":"rtc_token","room":"房间","stream":"房间_账号","request_id":"唯一请求编号"}`。
- 成功：`rtc_token`，包含 `url/room/identity/token/expires_at/request_id`；失败：`rtc_error`，包含 `code/msg/request_id`。
- 必须已认证且已入房；身份由服务端会话决定，拒绝跨房间和冒用身份。令牌只授予当前房间的媒体发布/订阅，不授予管理或数据消息权限；聊天和白板继续走 Go。
- 短期令牌限制初次连接有效期；SFU 会主动刷新在场成员的令牌，不能将原始 TTL 当作全部缓存凭据的有效期。[授权说明](https://docs.livekit.io/frontends/reference/tokens-grants/)
- 本地部署启用 `[rtc] admission_enabled=true`、`admission_listen=0.0.0.0:7880`、`upstream_url=http://127.0.0.1:7885`。升级和配置步骤见 [服务部署](../deploy/livekit/README.md#3-业务令牌与媒体准入)。Go 示例默认关闭，不能仅修改客户端就视为已启用。

## 主持人踢人与当前边界

- Go 校验当前房间的主持人/联席权限，用仅留服务端、限定房间的 `roomAdmin` 凭据调用 LiveKit `RemoveParticipant`。等待期间不持有全局房间锁；失败返回 `cmd_error`，不提交业务移出。成员已不在 SFU 时按幂等成功处理。
- 成功后移出业务成员、发送退出通知并关闭其业务连接，返回 `cmd_result`。同一账号在该业务房间存续期间不能正常重新入房或取得新令牌；房间清空后解除。该拦截在 Go 内存中，重启不会保留。
- **媒体准入已部署**：公开 `7880` 由 Go 校验 JWT 签名、有效期、房间、身份及当前业务入房会话后代理；SFU HTTP/管理接口仅监听 `127.0.0.1:7885`，客户端不能直接访问。媒体仍走 ICE `7881/7882`，不会经过 HTTP 代理。
- 每次新的业务入房生成随机会话标识，写入签名令牌的标准 `metadata`；LiveKit 刷新令牌仍保留该字段。离会、换房、移出或 Go 重启后，旧会话不能通过公开入口；关闭业务成员会取消其代理连接。保持业务 WebSocket 在线是继续使用媒体的条件。
- 2026-11-27 合成测试：目标忽略 `ctrl` 仍被 SFU 断开，音视频停止；越权踢人与业务重入被拒绝；缓存 JWT 重放返回 `403`、接收帧数为 0、退出码 0。另已验证正常媒体收发/重入、离会再入后旧令牌仍被拒绝、客户端不能直连内部 `7885`。
- 该措施在 Go 入口执行准入，不改变自托管 SFU 本身的 JWT 撤销机制。SFU 必须保持仅本机 HTTP 监听；不要另外公开可绕过准入的 HTTP/WS 入口。踢出名单仍按业务房间生命周期保存在内存中；房间清空或 Go 重启后允许重新走正常登录入房。[自托管说明](https://docs.livekit.io/frontends/reference/tokens-grants/#self-hosted-deployments)

手工测试：A 为主持人，B 入房，由 A 在成员菜单移出 B。B 再登录相同房间应提示已被移出；两端都离开、业务房间清空后可重新测试。地址和端口不变。

## 麦克风与摄像头会控

- 主持人可控制本房间成员；联席仅可控制普通成员。Go 校验权限后，在全局锁外调用 SFU 的 `GetParticipant` / `MutePublishedTrack`，等待目标类型的现有轨道静音确认，再提交业务状态及 `cmd_result`。错误返回 `cmd_error`；部分轨道已成功时会提示重试，不报告全部完成。
- `mute_audio` / `mute_video` 即使目标忽略 `ctrl` 也能作用于已发布轨道。无对应轨道时只同步关闭状态，供正常客户端后续发布时采用。该操作不是持续禁言或禁止重新发布，成员仍可自行重新开启媒体。
- `unmute_audio` / `unmute_video` 为恢复请求，不开启 SFU 的 `enable_remote_unmute`。正常 Qt 客户端执行开关并回报 `update` 后，成员列表才变为开启；目标离线或不执行时不预先显示已恢复。[SFU API 说明](https://docs.livekit.io/reference/other/roomservice-api/#mutepublishedtrack)
- 回执 `state`：`applied` 表示现有轨道已确认关闭，`state_only` 表示无对应轨道而仅同步业务状态，`requested` 表示恢复请求已发出。恢复请求归档为 `unmute_audio_requested` / `unmute_video_requested`，与客户端随后报告的开启事件区分。
- 关闭远端视频后，Qt 清除其缓存画面和焦点画面并显示占位；恢复后等待新帧。2026-11-28：权限、失败、并发与换房测试及 race 检查通过；真实 Go/SFU/Qt 合成联调中，静音后音频能量为 0 且视频继续，关闭视频后 0 新帧且音频继续，两项恢复均通过，退出码 0。

单机验收：A 先入房成为主持人，B 用另一账号入房并开始会议；A 在成员菜单依次操作 B 的静音、恢复麦克风、关闭和恢复摄像头，核对实际播放与成员开关。只让 B 使用物理摄像头，并戴耳机。

## 主持权限与停止共享

- 同一房间保持一名主持人，只有主持人能转移主持权及设置/取消联席。转移后旧主持人立即成为普通成员；主持人离会优先由在线联席接任，同级按流标识排序选出。操作成功或失败均有明确回执。
- `stop_share` 先返回 `state=requested` 及 `request_id`，共享标记继续保持。Qt 切换采集源，收到新源首帧后回报 `share=false` 和 `share_request_id`，服务端才返回 `state=applied`。切换期间显示“视频源切换中”，忽略旧源确认及过时状态快照。
- 8 秒未确认会返回超时错误；目标离会或请求未送达也返回失败。迟到的当前会话确认可更新实际状态，超时记录仍保留；旧入房会话及已重新开启共享后的旧回复不会覆盖新状态。手动关闭共享的无编号更新仍兼容。
- 当前摄像头/共享复用同一视频轨道，停止共享属于客户端配合的源切换请求。目标忽略请求时会超时，不宣称 SFU 已强制切回摄像头；关闭视频、踢人仍有各自的 SFU 执行路径。
- 2026-11-28：三客户端协议测试通过；31 秒合成媒体验证超时保持共享、确认后由共享色块恢复为摄像头色块、角色变更及越权拒绝，双方收到 865/866 帧，退出码 0。[真实采集源测试](../experiments/capture_source/README.md) 也通过摄像头→测试窗口→摄像头的首帧确认。

单机验收：A 先入房成为主持人，B 用另一账号开启会议和共享；A 停止 B 的共享，核对共享标记与摄像头恢复。再设置/取消 B 的联席，并将主持权转给 B，确认 A 失去管理权限。

## 已接入与验证范围

- 主窗口已接入 RTC 分支：入房接收媒体，开始会议发布采集帧/PCM；复用宫格、焦点、美颜/虚拟背景后的画面及本地录制入口。RTC 编码和拥塞控制交给 SDK，不再启动 RTMP 的编码/推拉流线程。
- 摄像头发送只保留最新待处理帧，PCM 队列上限约 200ms；接收回调使用独立邮箱，UI 定时取出，避免逐帧堆积 Qt 事件。旧会话异步销毁，完成后才用相同身份重新连接。
- 当前采集及录制接口仍为 44.1kHz 单声道 S16；有状态重采样为 48kHz、10ms 帧送入 RTC，保留不足一帧的余量。远端音频转换回录制格式，播放全部远端音轨，不播放自己。
- 2026-11-26：主工程 MSVC/C++17 Debug 构建通过；[Qt 合成媒体测试](../experiments/qt_rtc) 经真实 Go 认证、令牌与 SFU 完成双向 RGBA/PCM、迟到入会、静音恢复、重新入会及重复退出，退出码 0；鉴权反例通过。
- 2026-11-27 用户实机反馈：单机双客户端 A 发布、B 接收的实时画面、声音、美颜、静音、摄像头关闭、退出重入和共享正常。录制文件已生成，检查含 H.264/AAC；默认保存 D 盘。
- 2026-11-28 用户确认主持权转移、联席设置/取消、主持人离会、共享源、录制回放和音画同步大致正常。D3 工作台已实现，真实音视频发布后返回首页再进入、重新发布测试通过。

按用户决定，30 分钟长稳、断网/弱网、跨设备公网验证及相应策略调优统一留到 D7 云端阶段，不阻塞 D3–D6，也不视为已通过。当前外部 PCM 接入未完成回声消除；先用耳机验证。SDK 在退出测试偶见 unknown FFI handle 或已关闭会话的协商提示，暂未导致本轮失败，仍保留排查项。首次订阅长时间无视频帧时做有次数上限的重新订阅，需在网络专项中继续观察。

当前顺序与验收边界以 [主计划](../docs/毕业设计开发与部署计划.md) 为准：D3 首页已通过，剩余既有功能回归并行保留；D4 已接入本场聊天持久化与迟到/重入补取，下一步开发共享 ASR。详见 [记录边界](../docs/D4_共享会议记录.md)。
