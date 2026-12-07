# 共享 AI 迁移验证

## 自动化

### D6 故障降级与本地验收

不停止现有 AI/ASR 服务制造故障，也不调用收费模型：

1. `golangSignaling` 中运行 `go test -race ./...`、`go vet ./...`。`degradation_test.go` 用隔离 HTTP 服务注入 503、异常 JSON、供应商认证错误、超时、超大响应和连接拒绝，检查异步等待/取消、重定向隔离、授权回收，以及聊天/白板/会控/媒体凭证仍可用；另覆盖 ASR 启动失败重试、工作进程断开后旧转写仍可读。存储为合成内存 fixture，不冒充真实数据库或模型评测。
2. Qt 构建并运行 `experiments/meeting_agent` 与 `experiments/recorder_ui`：问答失败保留输入、不自动重问或保存失败内容；已有总结保留；换场后的旧转写错误、重复/迟到停止回执不得影响新请求。
3. 真实 Go/MySQL 的双房间与会后记录验收：

```powershell
.\pythonMeetingService\.venv\Scripts\python.exe -X utf8 .\experiments\shared_ai\check_local_acceptance.py
powershell -NoProfile -ExecutionPolicy Bypass -File .\experiments\shared_ai\run_media_regression.ps1
```

第一条使用三个随机账号，验证迟到补读、跨房拒绝、私有隔离、重新登录查档案、同房间新场次不继承旧记录。私人问答仅写明确标记的合成 fixture，不冒充真实 LLM 输出；不启动转写或采集设备。

第二条需要已构建的 `experiments/qt_rtc`，依次验证双向收发/重入、单端发布、主持音视频控制、主持/联席和共享源确认；使用合成画面及 PCM，关闭本机播放，不打开摄像头/麦克风。结果、逐模式日志与 JSON 回执保存在 D 盘 `build/webrtc/d6-media-*`；共约两分钟，不等于长稳、弱网或真实设备音画同步验收。

数据库核对/清理需上传对应验证脚本到 Ubuntu，以 sudo 执行 `verify_local_acceptance.py --nonce <本次8位随机值> --cleanup`，或 `verify_media_regression.py --room <回执中的房间> [--room <其他本次房间>] --cleanup`。只处理输出中明确指定、已经结束且没有非测试参与者的场次；不会按前缀批量删除全部历史测试。失败测试先检查原因，不能跳过范围校验清库。

以上分层验收：隔离故障注入、真实数据库协议回归、真实 SFU 合成媒体分别记录，不宣称已在同一场真人会议中停止生产服务验证。客户端安装包、真实设备完整演示和 D7 公网专项另行验收。

2026-12-07：Go 全套 race/vet、Linux 服务器单测、Qt 助手29项与记录器10项通过；真实数据库三场次/双房间/私人隔离及四种合成媒体模式退出码均为0，测试数据经范围校验清理。关闭阶段仍可见 SDK 的连接关闭/重连告警，本轮未改动 SDK 内核，不宣称媒体日志已全部消除或完成长稳验收。

- Go：`go test -race ./...`、`go vet ./...`，覆盖认证身份、私有响应、速率限制、取消、场次/入会代次与服务器记录器凭据隔离。
- Python：分别在两个服务目录运行 `python -m unittest discover -s tests`，包括内部服务密钥验证与部署配置保留。
- Qt：构建 `experiments/meeting_agent`、`experiments/recorder_ui`；设置 `SMARTMEET_TEST_VISION=1` 可使用已安装的本地运行环境验证双视觉进程、真实分割请求及独立退出。产物和日志只放 D 盘构建目录。

## 真实集成

### VAD 音轨回归

```powershell
.\pythonMeetingService\.venv\Scripts\python.exe -X utf8 .\experiments\meeting_asr\check_vad.py
```

2026-12-04 本地 Ubuntu 通过：8 秒合成低幅非零噪声没有语音归档，随后中英文官方样本由服务器 ASR 保存，片段不超过 8 秒，发起人离会后继续。不采集真人麦克风、不调用 LLM，不代表现场多人准确率。输出测试房间后，可在 Ubuntu 用 `verify_database.py --room <shared_smoke_随机值> --expect-vad` 核对 1 条聊天、至少 2 条语音和时长上限，并仅清理本次测试数据。

### 问答与托管

Ubuntu 已部署 Go / MySQL / LiveKit / AI / ASR 后，在项目根目录运行：

```powershell
.\pythonMeetingService\.venv\Scripts\python.exe -X utf8 .\experiments\shared_ai\check_server.py --live-llm
```

`--live-llm` 明确启用一次真实问答及工具调用，会产生供应商费用；不加时只检查服务器转写。脚本创建严格命名的临时房间和账号，使用合成会议内容与公开测试 WAV，不采集麦克风或读取真实会议。

检查：客户端只使用业务 WS 与 RTC；私人问题仅返回本人；保存后另一用户读不到；主持人离会仍能收到服务器转写；后续主持人能停止。输出仅包含汇总，不输出凭据或正文。

真实问答+ASR 全流程通过后，可在 Ubuntu 以 sudo 执行 `verify_database.py --room <脚本输出的shared_smoke_随机值> --expect-complete`，核对一条公开聊天、至少一条语音记录及一轮私有问答，并仅清理这一测试房间。仅测 ASR 时不要使用 `--expect-complete`。

2026-12-02 全流程通过；2026-12-03 续作再次完成真实模型、服务器 SFU/ASR 与私人隔离联调，并检查五项服务、开机托管和无内部密钥请求被拒绝。数据库每次均核对为 1 条聊天、至少 1 条语音、1 轮私有问答，并仅清理测试数据。

续作验证：Go race/vet 通过；Python 问答 11 项、语音与部署 29 项通过；Qt 助手/真实视觉 11 项、记录器 7 项通过；两个客户端 Debug 构建通过。视觉测试用合成图像实际运行人像分割，验证双实例端口隔离、LLM 禁用与独立退出。以上不是公网网络专项、真实摄像头效果或用户最终界面验收。
