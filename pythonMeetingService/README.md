# 会议语音服务：ASR 底座（D4）

当前实现 **短音频转文字**：独立 Python 进程 + sherpa-onnx 2.0.3 + SenseVoice int8，默认使用 CPU、2 个推理线程，不调用收费语音 API。它与个人问答/视觉服务 `pythonAiService:18080` 分开运行。

**共享记录器已接入主持人开关、独立托管、Go 转写入库与本场历史补取；Qt 使用独立“转写”页，尚无逐字字幕或纪要。Go 仓库模板默认禁用，本地 Ubuntu 已显式启用；普通会议不会自动监听。** [操作与边界](../docs/D4_共享音轨记录器.md)

## 本机运行

在项目根目录执行；建议 Python 3.12 x64：

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\pythonMeetingService\setup-local.ps1
powershell -NoProfile -ExecutionPolicy Bypass -File .\pythonMeetingService\run-local.ps1
```

首次安装下载依赖及约 155 MiB 的模型压缩包；安装器核对 GitHub 发布资产的固定 SHA-256，只解包白名单文件，并保留原模型许可。当前机器已安装，无需重新下载。配置为 `meeting_service.ini`，可用 `SMARTMEET_MEETING_CONFIG` 指定另一份配置。

- 模型：`D:\QTcoding\SmartMeet\pythonMeetingService\models\sensevoice`，模型权重约 228 MiB；不上传 Git。
- 虚拟环境在本目录 `.venv`；安装缓存和临时文件放在项目 D 盘 `build/asr`，不使用 C 盘保存模型。
- 服务仅监听 `127.0.0.1:18081`，前台运行，`Ctrl+C` 关闭服务及其记录器；端口占用时不会再启动一份。不要直接暴露公网。
- 模型按首个有效语音请求加载；`/healthz` 中 `model_loaded=false` 不一定是故障，先看依赖和模型文件是否齐全。

另开终端，使用官方随附样本验证 HTTP 接口：

```powershell
.\pythonMeetingService\.venv\Scripts\python.exe -X utf8 .\pythonMeetingService\transcribe_file.py .\pythonMeetingService\models\sensevoice\test_wavs\zh.wav --url http://127.0.0.1:18081
```

去掉 `--url` 可直接离线识别；将路径换成自己的 **16 位 PCM WAV，单/双声道，不超过 30 秒**。无需麦克风权限即可先验证样本。

## 共享转写

- 首次使用记录器安装 `setup-local.ps1 -Recorder`；当前开发机已安装，不必重复下载。
- 服务保持运行，Qt 主持人通过“更多 → 开启共享转写”确认保存/共享规则；“停止共享转写”由当前主持人操作。当前成员可浏览本场记录，包括迟到前已保存的公开转写。
- Qt 在实际读取的 `smartmeet.ini` 中使用 `[meeting_service] url=http://127.0.0.1:18081`。启动失败会请求 Go 回收对应任务，不影响后续新任务。
- 本服务 `meeting_service.ini` 的 `[recorder]` 配置：`enabled` 控制托管入口；`signal_url`、`rtc_url` 限定允许连接的端点；`max_workers=2` 限制并发记录器（1–4）。变更地址需与本地业务环境一致。
- 进程独立于 Qt：发起人离会但仍有成员时继续；当前主持人停止、会议清空或语音服务退出时结束。**托管服务不是 Windows 常驻服务，关闭终端或电脑仍会中断记录。**
- 正文经受限控制连接交给 Go 验证并保存，成功后广播到独立“转写”页；缺口不伪造发言。托管器不另存正文或 SDK 日志，`segments` 统计已确认保存的语音片段；单独运行 `recorder.py --asr` 会输出正文，只用于受控测试。
- 归档队列最多 16 条；确认超时/短时存储失败按同一消息 ID 最多尝试两次，仍失败或队列满则停止记录器，避免持续误报正在成功归档。停止时未提交/仍识别的片段可能丢失；正常结束不保证最后一句完整。

## 接口与边界

- `GET /healthz`：ASR 依赖、模型加载、排队情况；`recorders` 返回托管开关、活跃数和容量。
- `POST /recorders`：由 Qt 转交 Go 的 `run_id/session_id/room/token/url` 加当前 `signal_url`，接收后返回 `202` 及安全状态；**不代表已连接媒体**。凭据只通过请求体和子进程标准输入传递，不写命令行或日志。
- `GET /recorders/{run_id}`：本机查询 `run_id/state/segments/error`；没有正文或凭据。停止不经本机 HTTP，而由当前主持人经已认证 Go 连接撤销授权。
- `POST /transcribe`：`audio_base64` 为原始 PCM16LE 的 Base64（**不是 WAV 文件整体**）；另传 `sample_rate`、`channels`、`request_id`。
- 支持 8/16/22.05/24/32/44.1/48kHz，单/双声道；WAV 工具会读取文件头并提取 PCM。返回文本、语言、音频时长、处理耗时及 RTF；没有词级时间戳或置信度。
- 单工作线程串行推理，默认最多 2 个请求（含正在执行的），超出返回 `429`；模型缺失/禁用返回 `503`，非法音频返回 `400/413/422`，不以固定答案兜底。原始音频不落盘、不记录正文。
- 请求取消不会错误地释放仍在推理的名额；退出等待工作线程收尾。全零数字静音返回空文本，不代表已实现 VAD 或说话人检测。
- 这是**非流式短片段识别**；共享记录器按成员订阅音轨、切分并绑定认证身份。`/transcribe` 本身不接受房间/成员身份、不直接写 MySQL；归档只走已绑定记录器的 Go 控制连接。

## 验证与下一步

```powershell
cd pythonMeetingService
.\.venv\Scripts\python.exe -X utf8 -m unittest discover -s tests -v
```

测试依赖见 `requirements-test.txt`。真实 HTTP 复测脚本：`experiments/meeting_asr/check_http.py`。

2026-11-28 本机短样本：5.59 秒中文冷启动约 1.40 秒、模型复用约 0.23 秒，7.15 秒英文约 0.27 秒；推理期间健康检查最大约 14ms。仅是当前机器样本结果，**不代表多人并发能力、会议准确率或弱网验收**。通用模型仍有同音字/术语误识别，需使用真实组会录音评估。

转写入库与迟到补取已由用户确认测试通过，当前进入 D5 只读会议助手；在 18080 AI 服务的会议模式查询记录，18081 仍只负责语音转写与记录器托管。

记录器：独立 `recorder.py` 实现受限凭据绑定、授权成员音轨选择、分段及可选 ASR，凭据只从标准输入读取。SDK 安装用 `setup-local.ps1 -Recorder`；测试依赖已包含这些包。Qt 已增加共享记录器状态提示，仓库模板仍默认关闭。

2026-11-30：本地 Ubuntu 已部署转写迁移，真实 SFU/ASR 入库、发起人离会继续及异常退出回收通过；Python 25 项测试通过，另验证 106 条记录的分页、幂等、身份约束及重入补取。[复测入口](../experiments/recorder_ui/README.md)。这不是多人识别准确率、长稳或弱网验收。

选型与来源：[官方模型说明](https://k2-fsa.github.io/sherpa/onnx/sense-voice/pretrained.html)、[官方 Python 示例](https://github.com/k2-fsa/sherpa-onnx/blob/v2.0.3/python-api-examples/offline-sense-voice-ctc-decode-files.py)。模型版本、下载地址、摘要见 `models/manifest.json`；模型使用须遵守其随附许可。
