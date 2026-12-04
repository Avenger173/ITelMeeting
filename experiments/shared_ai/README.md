# 共享 AI 迁移验证

## 自动化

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
