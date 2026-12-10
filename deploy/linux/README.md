# 共享 AI 服务部署

面向 Ubuntu 22.04 x86_64 的同机部署：Go 业务入口、LiveKit、MySQL 已安装；问答和共享转写作为独立 systemd 服务运行，普通客户端不需要启动这两项 Python 服务。

换机前可先生成 [服务端迁移准备包](./server-bundle.md)：统一 Go/SFU、Python 源码与可选语音模型，提供摘要校验、安全解包和只读主机预检；不复制私有配置或数据库，不自动安装/迁移，不等同公网或完整离线部署。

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

当前 Go 启动时自动应用幂等建表，包括私有问答、总结、纪要和 `006_meeting_archives.sql` 的档案/参与者表；升级前先备份 MySQL。旧场次仅依据已保存记录补认作者，不猜测沉默成员或发起人；启动将旧的活动场次标为中断。纪要保留修订与摘要来源，不删除既有数据。升级失败应查启动日志与备份，不删表重试。

## 运维与限制

### 数据库备份与恢复演练

在 Ubuntu 上以 sudo 执行仓库中的工具，使用本机 MySQL root socket 认证，不在参数中填写数据库密码：

```bash
sudo python3 deploy/linux/backup_database.py backup --verify
sudo python3 deploy/linux/backup_database.py verify --backup /opt/smartmeet/backups/database/<本次目录>
```

- 输出目录 0700，SQL、清单和校验回执 0600；包含当前全部 11 张应用表，包括档案、私人问答及头像。不保存正文到日志，不上传 GitHub。
- 备份使用 InnoDB 事务快照；备份期间不要运行建表、升级或其他 DDL。[MySQL 官方说明](https://dev.mysql.com/doc/refman/8.0/en/mysqldump.html)
- 演练只新建随机临时库和仅能访问该库的账号，使用受限账号导入，校验结构、逐表行数与重新导出的内容摘要；结束后删除自己创建的临时对象。损坏文件、公开权限、符号/硬链接与不完整表清单会拒绝；不覆盖或清空 `smartmeet`，不重启会议服务。
- 正常结束及可处理失败会清理临时对象；断电或强杀可能留下 `smartmeet_restorecheck_` 库及 `sm_restore_` 账号，须管理员核对后清理。工具不会为“清理”而批量删除既有库或账号。
- 仅支持本工具生成、可信管理员保管的当前 MySQL 8.0 备份，不接受任意 SQL，也不提供生产库覆盖命令。导入使用非交互 binary mode，禁用本地客户端命令执行。[客户端说明](https://dev.mysql.com/doc/refman/8.0/en/mysql-command-options.html)
- 校验通过不代表完整环境可恢复：私有配置、模型、客户端录像和 D 盘索引需分别备份；不包含 MySQL 系统账号/授权。SQL 含私人记录和账号哈希，复制离机前加密，不放公共网盘或仓库。
- 当前备份仍在虚拟机磁盘，不能抵御虚拟机/磁盘丢失；应另存受保护的 D 盘副本或异机副本。云端迁移时还需在目标环境重新演练。

单测：`python -m unittest discover -s deploy/linux/tests -v`。Linux root 环境包含文件所有权/权限测试；Windows 会跳过这两项。单测只用合成文件与 mock SQL，不连接真实业务库。

### 服务管理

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
