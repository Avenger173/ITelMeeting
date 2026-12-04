# 运行指南

## 服务端

先启动 Ubuntu。Go / MySQL / LiveKit，以及已经部署的共享问答和转写由 systemd 管理，不需要用户打开 Windows Python 终端。

```bash
systemctl is-active mysql smartmeet-go-signal smartmeet-livekit smartmeet-ai smartmeet-meeting
```

首次安装见 [业务服务](../golangSignaling/deploy/linux/README.md)、[媒体服务](../deploy/livekit/README.md) 和 [共享 AI](../deploy/linux/README.md)。虚拟机网络故障按 [Windows 网络恢复脚本](../deploy/windows/start-local-network.ps1) 排查；该脚本只用于开发环境且需要管理员权限。

## 客户端

1. 完成 [Windows 构建](../rtc/README.md)，配置客户端能访问的业务和 RTC 地址，不把服务器的 `127.0.0.1` 填成客户端远程地址。
2. 在配置的 `[ai]` 保持 `assistant_transport=server`。该模式通过已认证业务连接调用共享服务，不在客户端填写平台 LLM Key。
3. 已有开发构建可在项目根目录执行：

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\rtc\run-local.ps1
```

进入房间后即可打开 AI 助手。主持人在“更多”中确认开启共享转写；先启动服务不代表已经开始监听会议。个人问答不会自动出现在公开聊天或转写中。

助手工具栏的“阶段摘要”用于共享回顾：主持人 / 联席点击“生成新的阶段摘要”后调用模型并保存；普通成员和迟到成员可刷新最近 5 份已保存版本，不调用模型。点击引用可看公开来源片段。摘要不含私人问答，也不替代正式纪要；生成期间的新消息可能不在快照中。

在摘要窗口选中一份摘要，点击“会议纪要”：主持人 / 联席可从所选摘要起草，人工修改五组内容并保存；其他成员可查看和导出。起草、编辑和保存不再次调用模型。遇到版本冲突先导出本地草稿，再刷新合并；保存超时可重试同一请求。默认导出目录为 `D:/SmartMeetData/Minutes`，支持 `.md` / `.txt`；本地草稿与已保存版本会明确区分。请在离会前保存或导出未保存编辑。

录制文件可从首页或会中入口打开保存目录。应用默认写入 D 盘，可自行选择位置；不要依赖程序构建目录存储长期录像。

## 本地视觉功能

美颜和 RNNoise 使用本机 C++ 处理。虚拟背景 / YOLO 在首次需要时由客户端自动拉起独立本地进程，不弹终端；每个客户端使用独立回环端口，关闭一个不会中断另一个。关闭会议窗口时正常回收，进程也监测控制管道断开以退出；日志默认 `D:/SmartMeetData/Logs/Vision`。

源码运行仍须先安装 `pythonAiService/.venv` 与本地视觉模型；发行打包也须带上对应运行环境，不能只复制一个 exe。视觉专用 `vision_service.ini` 不含平台 Key，自动进程会清除继承的模型密钥并禁用 LLM。缺少视觉环境只影响视觉效果，不影响会议和服务器问答。可用 `[ai] vision_auto_start=false` 切回开发人员手动管理，详见 [AI 服务说明](../pythonAiService/README.md)。

`run-local-services.ps1` 仅为开发人员保留，用于本机调试 Python 服务，不是普通用户的入会步骤。

## 排障

| 现象 | 优先检查 |
|---|---|
| 无法登录或入会 | Ubuntu、VMware 网络、Go 地址和端口 |
| 能入会但无媒体 | RTC 地址、媒体准入、UDP 可达性 |
| 问答提示服务器未就绪 | Go 网关配置及服务器 `smartmeet-ai`，不要先启动本机 18080 |
| 共享转写未启动 | 主持权限、服务器 `smartmeet-meeting`、模型与媒体端点 |
| 虚拟背景不可用 | 本机视觉服务和模型，不是服务器 ASR |
| 迟到成员看不到此前发言 | 是否在当时已开启转写、是否仍为同一场次；未采集的音频不能补回 |

健康检查只说明服务可访问或配置齐全，不代表模型密钥、余额、媒体与多人识别质量均已验证。
