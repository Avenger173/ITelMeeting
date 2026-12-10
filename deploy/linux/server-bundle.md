# 服务端迁移准备包

用途：将已验证的服务程序、安装工具和固定版本资源收拢，便于后续换机器复现。**不是一键云端安装器，不含数据库、账号凭据或当前私有配置，不是完整离线包。** 当前局域网服务不变。

## 生成

仓库根目录执行，需 Python 3.10+、与 `go.mod` 匹配的 Go 工具链，以及已下载的固定 LiveKit Linux 压缩包：

```powershell
python deploy/linux/server_bundle.py build --livekit-archive build/webrtc/downloads/livekit_1.13.11_linux_amd64.tar.gz --with-asr-models
```

默认写入 D 盘项目的 `build/server-packages/`，包含 ZIP、外部 SHA-256、独立校验脚本及工作日志。每次新建目录，不覆盖现有交付包；失败的目录和 `.partial` 文件不能用于部署。

- Go 从当前源码交叉编译 Linux amd64，关闭 CGO；包内记录提交、工作区是否有改动、Go 版本和逐文件摘要。
- Python 源码使用明确白名单，不递归复制工作目录；排除 `.venv`、测试图片、视觉模型、ini、日志和数据库备份。SQL 迁移已嵌入 Go，无需额外导入建表文件。
- `--with-asr-models` 仅包含已下载校验的 SenseVoice INT8、词表、许可及来源/内容摘要，不含录音样本；不加参数需在安装前另行准备模型。已有本地下载元数据须可信，校验不会凭空证明文件来源。
- SFU 包核对仓库固定版本摘要，不自动更新版本。APT、Python wheels 和固定 VAD 仍需目标机联网获取；不宣称离线安装完成。
- 模板只含空 Key 和占位项。真实 LLM 配置应在目标机创建；数据库、SFU 和内部鉴权密钥继续由目标安装器生成，绝不复用开发机的密钥。

## 校验、解包与只读预检

优先使用可信源码或随包单独提供的校验脚本；外部摘要需通过可信渠道核对。SHA-256 能检查内容一致性，**不是发布者签名**。

```bash
python3 server_bundle.py extract --archive /path/server.zip --sha256 <外部摘要> --to /home/user/server-preparation
python3 /home/user/server-preparation/server_bundle.py verify --directory /home/user/server-preparation --check-host
```

先校验全部 ZIP 内容，再解压到不存在的新目录；拒绝路径穿越、重复条目、链接、额外文件和损坏内容。校验不会运行包内的安装器、执行 Go 程序、连接数据库、调用 LLM 或修改服务。主机预检仅报告 Ubuntu 22.04 / x86_64 / Python 及命令是否存在，不代表软件依赖、网络、模型或密钥可用。

## 部署顺序与边界

以下是管理员后续确认维护窗口后的顺序，**本轮不执行**：

1. 新的 Ubuntu 22.04 x86_64 测试机：`signal/install_local.py --check`，再按其说明安装 Go/MySQL；它创建新业务环境，不恢复旧数据。
2. `livekit/install_local.py --node-ip <本机私网地址> --check`，确认后安装，再运行 `livekit/configure_signaling.py`。现有 SFU 安装器只接受本机私网地址，不能直接填写云公网 IP 绕过限制。
3. 使用 `signal/deploy_recorder.py` 与包内 Go 二进制的摘要启用记录器权限；现有部署升级前先备份并确认没有活动会议。
4. 在目标机创建受限的私有 AI 配置，填写供应商参数，保持视觉关闭、会议工具地址回环。再用 `operations/install_shared_ai.py --bundle services.zip --sha256 <源码 ZIP 摘要> --private-config <目标机私有文件> --models assets/sensevoice`；无模型包先另行准备。此安装器成功后会删除传入的私有配置源文件，运行前阅读其说明。
5. 检查 `operations/check_shared_ai.py`，再通过真实客户端验收登录、媒体、记录器和问答。仅健康页成功不算完整可用。

**迁移旧数据独立处理**：源机私有备份/配置先加密离机保管；目标先做随机临时库恢复演练，确认后另行制定正式导入步骤。现有 `backup_database.py verify` 只演练临时库，不提供生产覆盖导入。正式切换前暂停写入做最终导出；保留原本地环境与回退路径，不同时向两套库写入。客户端 D 盘录像、索引与服务配置需单独迁移，不在本包中。

**云端仍缺的条件**：目标实例/可达地址、域名与证书、公网 ICE 地址映射、安全组、TLS/WSS、TURN 及受限网络回退、密钥注入和目标环境数据恢复。MySQL、SFU 管理 API、AI/ASR 内部端口不直接开放公网。相关条件未确认前，不修改当前客户端/服务器地址，也不执行本地服务重启或切换。
