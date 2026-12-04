# 共享 AI 服务部署

面向 Ubuntu 22.04 x86_64 的同机部署：Go 业务入口、LiveKit、MySQL 已安装；问答和共享转写作为独立 systemd 服务运行，普通客户端不需要启动这两项 Python 服务。

## 拓扑与配置

| 组件 | 监听 | 服务名 |
|---|---|---|
| Go 认证业务入口 | 配置的业务地址 | `smartmeet-go-signal` |
| 问答 / 会议 Agent | `127.0.0.1:18080` | `smartmeet-ai` |
| 共享转写 / 记录器 | `127.0.0.1:18081` | `smartmeet-meeting` |

客户端通过已登录、已入会的业务 WebSocket 提问或请求开启转写；Go 从认证状态获取用户和场次。Python 使用独立内部密钥验证调用，不对外开放其端口。LLM Key 只放在服务器私有配置中，记录器凭据不发送给普通客户端。

Go 配置的 `[ai_services]` 使用 `enabled`、`assistant_url`、`meeting_url`、`worker_signal_url`、`internal_key`。默认关闭，端点必须是数字回环地址，内部密钥至少 32 字节；不要提交真实值。客户端 `[ai] assistant_transport=server` 为默认行为；`local` 仅保留开发调试兼容。

## 安装

1. 安装 `python3-venv`、`libgomp1`，并准备服务源码、SenseVoice 模型及许可。Ubuntu 22.04 的 Python 3.10 使用条件锁定的 NumPy / websockets 版本；Windows 原版本不变。
2. 使用白名单文件制作源码 ZIP（两个 Python 服务的 `.py`、requirements、开发参考文件；**不含本机 ini / 密钥**），计算 SHA-256。问答服务须包含 `meeting_records.py`、`stage_summary.py`、`llm_options.py` 等被导入模块，不要只更新 `main.py`。模型目录应包含 `model.int8.onnx`、`tokens.txt`、许可和 `checksums.json`。
3. 通过 SSH 单独传输私有 AI 配置，设置 0600：LLM 参数按实际供应商填写；`[segment] enabled=false`、`[detect] enabled=false`，`[meeting_agent] backend_url=http://127.0.0.1:9001`。不要把 API Key 写进命令行。
4. 先部署支持网关的新 Go 二进制，再以 sudo 执行安装器：

```bash
python3 install_shared_ai.py \
  --bundle /path/to/services.zip --sha256 <ZIP_SHA256> \
  --private-config /path/to/ai.private.ini --models /path/to/asr-models
```

安装器核对源码和模型摘要，创建非登录用户 `smartmeet-ai`，将服务部署至 `/opt/smartmeet/services`。内部密钥位于 root 私有的 `/etc/smartmeet/ai.env`；LLM 配置只允许服务用户读取。两个服务健康后才启用 Go 网关，保留原 Go 配置备份；源私有配置在成功后删除。不覆盖 DB/RTC 配置。

共享转写默认使用 Silero VAD。源码包须含 `vad.py`、`download_vad.py` 和 `models/SILERO_VAD_LICENSE.txt`；安装器另下载并校验约 629 KiB 的固定 VAD 模型，不上传 Git。离线升级时可事先传输已校验模型至配置的 `[vad] model` 位置；配置和文件缺失不能用“健康页可打开”替代记录器启动验证。重启语音服务会结束当前转写，需主持人重新开启，但不需要重启 Go/SFU。

这是受信任管理员使用的安装工具，不是自动下载或自动恢复业务数据的工具。升级前应备份数据库和私有配置，并安排重启窗口；Go 重启会结束当前内存场次。

当前 Go 启动时自动应用幂等建表，包括 `003_private_assistant.sql`、`004_meeting_summaries.sql` 和 `005_meeting_minutes.sql`；升级前先备份 MySQL，不手动删除旧表。纪要按场次追加人工修订并关联原摘要，保留既有配置、模型、问答与记录。升级失败不应删除表重试，应先查启动日志与备份。

## 运维与限制

```bash
systemctl status smartmeet-ai smartmeet-meeting --no-pager
journalctl -u smartmeet-ai -u smartmeet-meeting -n 50 --no-pager
```

- systemd 管理开机启动与故障重启，Python 接口仅监听回环地址；公网业务入口仍需配置 HTTPS / WSS，不能直接开放 Python 端口。
- 当前网关最多并行 2 个问答任务，每账号每分钟最多 6 次；每次最长 180 秒。请求取消不保证立即停止供应商计费，这不是精确金额预算系统。
- 本机低配部署先限制为 1 个会议记录器、ASR 1 个计算线程；支持多少成员、是否需要扩容必须实测，不能由健康检查推断。
- 转写必须由主持人确认开启；发起客户端退出后仍可继续，直到当前主持人停止、会议清空、授权失效或服务中断。
- 不自动录制原始音频；日志不应包含正文、凭据或模型 Key。更换 Key 后重启 `smartmeet-ai`。
- 本地视觉推理不在此处部署，不能让实时画面绕服务器做背景处理。
