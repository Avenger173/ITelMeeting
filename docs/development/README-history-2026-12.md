# 历史 README 归档

此文档仅保留重整前的开发记录，不作为当前功能或部署状态的依据。当前进度见同目录开发索引；对外介绍以仓库首页为准。

---

# ITELMeeting-SmartMeet

基于 **Qt 6 + FFmpeg + OpenCV + Golang + Python + ZLMediaKit** 的 Windows 多人音视频协作项目，当前升级场景聚焦课题组例行组会。

当前本地测试架构：
- 媒体链：本地默认 `WebRTC + SFU`，本地功能验证通过；保留 `RTMP` 回退
- 信令服务：`golangSignaling`
- 数据库：`MySQL`
- 媒体服务：现有 RTMP 实现为 `ZLMediaKit`；本地新增 `LiveKit` SFU 与独立 C++ 原型
- AI 助手：`pythonAiService`
- 会议语音服务：`pythonMeetingService`，本地 CPU ASR、独立记录器托管、Go 转写入库及本场历史补取

WebRTC 已接入当前本地主链：真实音视频、美颜、静音、摄像头关闭、退出重入和共享正常；录制默认保存 D 盘。Go→SFU 强制踢人、业务重入拦截及媒体准入已部署，旧 JWT 重放被拒绝。2026-11-28 用户确认主持权、联席、主持人离会、共享源、录制回放与音画同步大致正常。长稳、弱网及网络策略调优明确后移云端阶段，不阻塞后续开发。构建及边界见 [Qt RTC 接入](../../rtc/README.md)。

本地运行补充：已修复中文 MSVC/Ninja 头文件依赖失效引起的混编、发布状态错位与退出堆断言；启动脚本改为独立启动并记录日志。同账号只保留先登录的连接，后登录提示账号在线；异常断网由心跳超时清理。两种先后发布顺序、50 秒合成媒体及真实采集后的退出已验证，操作见上述接入说明。

D3 首页已通过：启动先显示工作台，按需进入内置会议；会议窗口的“返回首页”（`Alt+Home`）或关闭按钮会结束会议并返回工作台。首页可打开录制目录，默认 `D:\SmartMeetData\Recordings`；关闭首页才退出软件。[首页导航与真实媒体重入测试](../../experiments/workbench/README.md) 已通过，其余既有功能继续并行回归。

D4 文字记录基础已接入本地服务：本场聊天先保存 MySQL 再广播，迟到入会自动分页补看，重入/手动同步去重；各场会议有独立 ID。聊天与转写使用独立记录页和游标；Agent 查询与纪要尚未接入。会话结束及服务重启边界见 [共享会议记录](../../docs/D4_共享会议记录.md)。

D4 共享转写已接入：[独立语音服务](../../pythonMeetingService/README.md) 按成员音轨分段识别，Go 校验身份后存入 `meeting_transcripts`，保存成功再广播。主持人在“更多 → 开启共享转写/停止共享转写”操作，需二次确认；“转写”页按成员/时间显示，迟到及重入自动补取，可手动同步。不会自动监听普通会议。

2026-11-30：用户确认 D4 转写测试通过。本地 Ubuntu 已更新，独立语音服务需保持运行；**不保存原始音频，转写可能有误，尚无会后浏览和纪要**。长稳与弱网仍留到 D7。

D5 进行中：AI 窗口的“会议助手（只读）”可调用工具读取本场聊天/转写并展示来源；真实 DeepSeek Pro 工具查询已联调通过，界面待验收。支持自愿保存及恢复本人本场私有问答，默认关闭且不广播。下一步阶段摘要，再做纪要编辑导出。[运行与边界](../../pythonAiService/README.md#12-d5-只读会议助手)

本机问答/视觉服务 **18080** 与共享转写服务 **18081** 是两个独立进程，但无需开两个窗口：在项目根目录执行 `powershell -NoProfile -ExecutionPolicy Bypass -File .\run-local-services.ps1`，一个窗口统一托管；已运行的服务直接复用。日志在 `build/local-services`，Ubuntu 仍需保持运行。详情见 [AI 服务启动说明](../../pythonAiService/README.md#4-安装与启动)。

当前执行路线：[开发与部署计划](../../docs/毕业设计开发与部署计划.md)，本地 Linux 部署后优先迁移 WebRTC，再开发共享会议记录、个人文字 Agent 与智能纪要，最后迁往云端。功能范围见 [首模块计划](../../docs/毕业设计首模块计划.md)，长期方向见 [模块规划](../../docs/长期愿景与模块规划.md)；原有 S/A 阶段保留为历史记录。AI 语音播报留作后续可选扩展。

---

## 目录

- [1. 项目定位](#1-项目定位)
- [2. 当前真实状态](#2-当前真实状态)
- [3. 系统架构](#3-系统架构)
- [4. 仓库结构](#4-仓库结构)
- [5. 已实现功能](#5-已实现功能)
- [6. 本地开发与联调](#6-本地开发与联调)
- [7. 云端部署基线](#7-云端部署基线)
- [8. AI 模块现状](#8-ai-模块现状)
- [9. 路线图](#9-路线图)
- [10. 已知问题](#10-已知问题)
- [11. 相关文档](#11-相关文档)

---

## 1. 项目定位

### 1.1 目标

这个项目的目标不是做一个“只会本地预览”的 demo，而是做一套：
- 可运行的 Windows 视频会议客户端
- 可部署到云端的信令 + 媒体 + 数据存储链路
- 可作为面试项目讲清楚的音视频工程实践

### 1.2 当前交付方向

当前优先级是：

1. 恢复本地 Linux 服务，验证 WebRTC 原型并完成媒体迁移
2. 回归既有功能，提供内置会议入口
3. 用共享记录、个人上下文问答与纪要解决迟到补看、结论遗漏和任务分工不清的问题
4. 本地验收后部署云端，渲染升级与其他模块后置

---

## 2. 当前真实状态

### 2.1 技术基线

| 模块 | 当前方案 |
|---|---|
| 客户端 UI | Qt Widgets + Qt Designer |
| 媒体链路 | 本地 WebRTC + SFU 功能验证通过；RTMP 保留对照，网络专项留到云端 |
| 编解码 | FFmpeg |
| 本地图像处理 | OpenCV |
| 业务信令 | Go WebSocket 服务 |
| 业务数据库 | MySQL |
| 媒体服务 | RTMP：ZLMediaKit；本地 RTC：LiveKit 1.13.11 |
| AI 服务 | Python FastAPI，本地 HTTP 调用 |

### 2.2 历史云端与当前本地部署

本地已验证（2026-11-26）：Ubuntu 22.04.5 虚拟机 `192.168.16.132`，Go 信令 `ws://192.168.16.132:9001`，MySQL 8.0.46 仅本机连接；业务协议、事件写库与重启通过，见 [本地部署说明](../../golangSignaling/deploy/linux/README.md)。LiveKit SFU `ws://192.168.16.132:7880`，三项服务均启用开机启动。独立原型验证见 [原型记录](../../experiments/webrtc_cpp/README.md)；Qt 的认证令牌、合成收发与重入测试见 [Qt 联调记录](../../experiments/qt_rtc/README.md)，当前继续 D3 功能回归，网络专项留到云端。

旧云实例可能已释放，实际状态待控制台确认。以下为过去已完成的部署记录，不代表云端服务仍在线：
- `golangSignaling` 替换旧 `signalTest` 成为线上主信令
- Go 信令通过 `systemd` 托管，服务名为 `smartmeet-go-signal`
- MySQL 已作为线上默认持久化数据库
- `meeting_events` 与 `users` 已正常建表和写入
- 旧 `smartmeet-signal` 已退役并 `mask`

### 2.3 当前开发状态

当前推荐开发主线：
- Linux 的 Go/MySQL/LiveKit、Qt 发布订阅及媒体准入已接入，本地会议功能验证通过
- 工作台首页与内置会议入口已实现，继续既有功能回归；长稳、弱网与策略调优后移云端
- D4 本场聊天及转写持久化、独立转写页、迟到/重入补取已由用户测试通过
- D5 只读会议 Agent 和私有历史已接入，真实模型工具查询已通过，待界面验收；下一步是阶段摘要
- 复用独立助手窗口开发个人文字 Agent、按需阶段摘要与可编辑纪要；个人问答不广播，本地验收后再部署云端，详见 [执行计划](../../docs/毕业设计开发与部署计划.md)
- OpenGL 尚未正式开发，按性能需求安排；直播导播放入长期模块规划

---

## 3. 系统架构

### 3.1 客户端

客户端主流程：
- `WorkbenchWindow`：首页、按需打开会议、返回首页和录制目录入口
- `VideoCapture`：摄像头/屏幕采集、本地图像处理、美颜、共享源切换
- `AudioCapture`：麦克风采集
- RTC 适配层：预处理后的视频/PCM 交给 SDK，使用 SFU 发布订阅与播放
- RTMP 对照链：`AvNetEncoder` / `AvAudioEncoder` 编码，`RtmpPusher` 推流到 ZLM，`rtmppuller` 拉流播放
- `AvRecorder`：本地录制
- `MainWindow`：房间、成员、主持控制、白板、聊天、共享、录制、AI 助手入口

### 3.2 服务端

历史部署与现有代码对应的组件：
- `ZLMediaKit`
  - 负责 RTMP 媒体流收发
- `golangSignaling`
  - 负责房间管理
  - 成员状态同步
  - 聊天、白板、主持控制协议转发
  - 登录注册
  - MySQL 写入
- `MySQL`
  - 当前已确认核心表：
    - `users`
    - `meeting_events`
    - `meeting_sessions` / `meeting_chat_messages`：D4 本场文字记录
    - `meeting_transcripts`：分成员转写与可检测缺口
    - `meeting_private_assistant_turns`：用户自愿保存的本场私有问答，不进入公开聊天/转写

### 3.3 AI 服务

当前 AI 服务是独立本地服务：
- 目录：`pythonAiService`
- 协议：`Qt/C++ -> HTTP(JSON) -> Python`
- 当前已实现：
  - `GET /healthz`
  - `POST /assistant`

---

## 4. 仓库结构

### 4.1 客户端主工程

- `mainwindow.cpp/.h/.ui`
- `videocapture.cpp/.h`
- `audiocapture.cpp/.h`
- `avnetencoder.cpp/.h`
- `avaudioencoder.cpp/.h`
- `rtmppusher.cpp/.h`
- `rtmppuller.cpp/.h`
- `avrecorder.cpp/.h`
- `aiassistantdialog.cpp/.h/.ui`
- `smartmeet.ini`
- `CMakeLists.txt`

### 4.2 Go 信令

目录：`golangSignaling`

关键文件：
- `golangSignaling/cmd/signalserver/main.go`
- `golangSignaling/internal/server/hub.go`
- `golangSignaling/internal/storage/store.go`
- `golangSignaling/internal/config/config.go`
- `golangSignaling/signalserver.example.ini`（复制为本机 `signalserver.ini`，实际凭据不入库）
- `golangSignaling/deploy/linux/smartmeet-go-signal.service`

### 4.3 Python AI 服务

目录：`pythonAiService`

关键文件：
- `pythonAiService/main.py`
- `pythonAiService/ai_service.example.ini`（复制为本机 `ai_service.ini`，实际 API Key 不入库）
- `pythonAiService/project_facts.md`
- `pythonAiService/requirements.txt`
- `pythonAiService/README.md`

### 4.4 历史兼容服务

目录：`D:\QTcoding\signalTest`

用途：
- 历史 C++ 信令实现
- 协议对照
- SQLite -> MySQL 迁移工具

---

## 5. 已实现功能

### 5.1 会议主链

- 摄像头/麦克风采集，工作台按需打开会议模块
- WebRTC + SFU 发布/订阅，保留 RTMP 推拉流对照
- H264/AAC 本地录制；RTC 使用 SDK 编解码
- 宫格显示
- 双击焦点放大
- RTC 播放全部远端音轨；RTMP 保留原焦点音频策略

### 5.2 房间与权限

- 登录/注册
- 房间加入/离开
- 成员列表同步
- 成员状态同步：
  - `pub`
  - `audio`
  - `video`
  - `share`
  - `role`
- 主持人控制：
  - 单人静音/恢复
  - 单人关/开摄像头
  - 踢出成员
  - 全体静音/恢复
  - 全体关/开摄像头
  - 联席主持设置/取消
  - 转主持

### 5.3 协作能力

- 聊天
- 白板绘制
- 白板撤销
- 白板清空
- 白板锁定/解锁
- 屏幕共享
- 窗口共享

### 5.4 本地能力

- 录制：开始前选择 MP4 保存位置，默认 `D:\SmartMeetData\Recordings`，可通过 ini 的 `recording/directory` 配置；记住上次选择，停止后显示完整路径并可打开所在文件夹
- 截图
- 基础美颜

### 5.5 AI 助手

当前已实现：
- 独立 AI 助手窗口
- 通用助手 / 项目助手双模式
- 最近几轮对话短期记忆
- 真实大模型优先
- 本地规则型回答兜底
- 项目事实知识源 `project_facts.md`

当前明确未实现：
- 不直接读取代码库
- 不直接查询数据库
- 不直接读取服务器实时状态
- 不广播到房间，默认仅当前客户端可见

会议模式已接入只读工具查询本场聊天/转写，并核验来源编号；支持勾选保存及恢复本人本场私有问答。通用/项目模式不会自动读取会议记录；摘要、纪要和会后历史浏览尚未实现。

---

## 6. 本地开发与联调

### 6.1 最小联调链路

首次克隆后，先执行 `python third_party/rnnoise/fetch_model.py` 下载并校验 RNNoise 官方模型源码，再构建客户端。此生成文件及模型权重不新增进 Git；缓存位于项目 `build/rnnoise`。已有本机文件会先核对 SHA256，不覆盖不匹配的自定义模型。

1. 启动 Ubuntu 虚拟机，MySQL、Go 信令、LiveKit 已设置开机自启；异常时见 [日常开机说明](../../rtc/README.md#日常开机)
2. 使用本地 WebRTC 配置：Go `ws://192.168.16.132:9001`，媒体由 LiveKit 处理；当前链路不依赖 ZLMediaKit
3. 启动两个 SmartMeet 客户端实例
4. 两端进入同一房间
5. 至少一端开始会议
6. 检查音视频、成员同步、主持控制、白板、聊天、共享

### 6.2 客户端配置

配置文件：
- `smartmeet.ini`

主要项：
- `network.active_profile`
- `profile.local.signal_url`
- `profile.local.media_transport`（当前为 `webrtc`，原 RTMP 链路按需切回）
- `profile.cloud.signal_url`
- `ai.enabled`
- `ai.service_url`
- `ai.timeout_ms`

### 6.3 AI 服务本地启动

```powershell
cd D:\QTcoding\SmartMeet\pythonAiService
if (-not (Test-Path .\ai_service.ini)) { Copy-Item .\ai_service.example.ini .\ai_service.ini }
python -m venv .venv
.\.venv\Scripts\activate
pip install -r requirements.txt
python -m uvicorn main:app --host 127.0.0.1 --port 18080
```

健康检查：

```powershell
curl http://127.0.0.1:18080/healthz
```

### 6.4 本地常见问题

- `QThread destroyed while thread is still running`
  - 多半是停止顺序不统一
- `QWindowsWindow::setGeometry...`
  - 一般是输入对话框尺寸警告，不一定影响主链
- 构建目录 `smartmeet.ini` 与仓库根目录 `smartmeet.ini` 不一致
  - 每次构建同步根目录 ini；以控制台打印的实际路径和配置为准。`SMARTMEET_CONFIG/SMARTMEET_PROFILE` 环境变量可覆盖默认值

---

## 7. 云端部署基线

以下服务名与命令作为历史 RTMP 部署参考；旧云端可用性待确认。WebRTC 媒体地址、UDP 端口与 TURN 按最终选型配置，重新部署按 [执行计划 D7](../../docs/毕业设计开发与部署计划.md) 进行。

### 7.1 历史线上拓扑

单机部署：
- Ubuntu ECS
- ZLMediaKit
- `smartmeet-go-signal`
- MySQL

### 7.2 历史线上信令服务

服务名：
- `smartmeet-go-signal`

监听端口：
- `9001`

常用命令：

```bash
systemctl status smartmeet-go-signal --no-pager
systemctl restart smartmeet-go-signal
journalctl -u smartmeet-go-signal -f -n 100 -l
```

### 7.3 历史线上媒体服务

服务名：
- `zlm`

常用命令：

```bash
systemctl status zlm --no-pager
systemctl restart zlm
journalctl -u zlm -f -n 100 -l
```

### 7.4 历史线上数据库

历史线上数据库：
- MySQL

已确认表：
- `users`
- `meeting_events`

验证命令：

```sql
USE smartmeet;
SHOW TABLES;
SELECT COUNT(*) FROM users;
SELECT COUNT(*) FROM meeting_events;
```

### 7.5 安全组建议

- TCP: `22`
- TCP: `1935`
- TCP: `9001`
- TCP: `8080`
- 可选：`80` / `443`

---

## 8. AI 模块现状

### 8.1 当前 A0/A1 已落地

当前 AI 线已完成：
- Python AI 服务目录搭建
- Qt 侧 HTTP 调用链
- 独立 AI 助手窗口
- 双模式切换
- 短期记忆
- 真实大模型接入
- 本地兜底
- 项目事实 grounding V1

### 8.2 当前 AI 助手行为

通用助手：
- 普通问题可正常回答
- SmartMeet 问题也可回答

项目助手：
- 优先回答 SmartMeet 相关问题
- 对未确认实现细节应更保守

### 8.3 当前 AI 助手边界

通用/项目助手不会：
- 自动扫源码
- 自动查数据库
- 自动读线上服务状态

如果要让它对“项目真实细节”回答更准，当前应该更新：
- `pythonAiService/project_facts.md`

而不是继续把事实硬编码进提示词。会议模式的受控查记录和私有历史使用方法见 [AI 服务说明](../../pythonAiService/README.md#12-d5-只读会议助手)。

### 8.4 已有 AI 能力与升级方向

- A1：独立助手窗口、双模式、短期会话历史与 LLM 调用。
- A2：人像分割与背景虚化、纯色、图片替换。
- A3：YOLO 本地预览叠框及菜单开关。
- A4：RNNoise 麦克风降噪处于本地开发状态，待独立提交与听感复测。
- 当前进度：D4 已通过；D5 真实模型只读查询和私有历史已通过联调，待界面验收；下一步阶段摘要，再做可编辑纪要，范围以 [首模块计划](../../docs/毕业设计首模块计划.md) 为准。
- 共享记录由后台持续采集，个人助手按权限查询；提问及回答默认私有。AI 语音合成、主动发言和停止播报不在本阶段范围内。

---

## 9. 路线图

### 9.1 主线阶段

| 阶段 | 状态 | 说明 |
|---|---|---|
| S0 | 已建立 | 基线冻结、回归模板、风险台账 |
| S1 | 已做过一轮 | 稳定性与 UI 收口 |
| S2 | 进行中 | 配置化继续收口 |
| S3 | 已落地 | SQLite/MySQL 双栈与 MySQL 主用 |
| S4 | 本地功能验证通过 | 当前按 D3 回归，长稳、弱网及策略调优留到 D7 云端 |
| S5 | 已完成 | Go 信令替换上线 |
| S6 | 未开始 | OpenGL 渲染升级（A5 前置基础） |
| S7 | 未开始 | 封版交付 |

### 9.2 AI 线阶段

| 阶段 | 状态 | 说明 |
|---|---|---|
| A0 | 已完成第一阶段 | Python AI 服务基础设施 |
| A1 | 已完成第一阶段 | AI 助手 |
| A2 | 已完成第一阶段 | AI 虚拟背景：虚化 / 纯色 / 图片背景已接入客户端 |
| A3 | 已完成当前调试阶段 | YOLO 增强：`/detect` 与 Qt 本地预览调试叠框已打通 |
| A4 | 本地开发中 | RNNoise 实时降噪与标准/增强两档，待独立提交及复测 |
| A5 | 未开始 | AI + OpenGL 结果叠加（依赖 S6） |

### 9.3 当前顺序

以 [开发与部署计划](../../docs/毕业设计开发与部署计划.md) 为当前执行路线：本地 Linux 部署 → WebRTC 原型与媒体迁移 → 既有功能回归及首页 → 共享记录与转写 → 个人文字 Agent 与纪要 → 本地验收 → 云端部署。

原有 S/A 表用于追溯已完成能力。S6/OpenGL 按性能需求安排，A5 依赖 S6；其他模块见 [长期规划](../../docs/长期愿景与模块规划.md)。

---

## 10. 已知问题

- 美颜在部分强参数下仍然不自然
- 共享切换后偶发短时卡顿
- 局部 UI 在分辨率变化时还会挤压
- 客户端仍有少量路径和配置耦合残留
- 根 `README` 之外的一些历史文档仍有待继续同步

---

## 11. 相关文档

### 当前计划与长期规划

- [开发与部署计划](../../docs/毕业设计开发与部署计划.md)
- [智能会议协作首模块计划](../../docs/毕业设计首模块计划.md)
- [音视频工作台长期规划](../../docs/长期愿景与模块规划.md)
- [本地 Ubuntu 信令部署](../../golangSignaling/deploy/linux/README.md)
- [本地 LiveKit 部署](../../deploy/livekit/README.md)
- [Windows C++ WebRTC 原型](../../experiments/webrtc_cpp/README.md)
- [Qt RTC 构建与接入](../../rtc/README.md)
- [Qt RTC 联调验证](../../experiments/qt_rtc/README.md)

### 回归与风险

- [S0 基线冻结回归清单](../../docs/S0_基线冻结回归清单.md)
- [S0 风险台账](../../docs/S0_风险台账.md)
- [S6 进入前盘点清单](../../docs/S6_进入前盘点清单.md)
- [S6 基线记录表](../../docs/S6_基线记录表.md)

### AI 服务

- [pythonAiService README](../../pythonAiService/README.md)
- [AI 项目事实文件](../../pythonAiService/project_facts.md)
- [A1 AI 助手验收清单](../../docs/A1_AI助手验收清单.md)
- [A2 AI 虚拟背景开发顺序](../../docs/A2_AI虚拟背景开发顺序.md)
- [A3 YOLO 增强开发顺序](../../docs/A3_YOLO增强开发顺序.md)

---

## 维护说明

这份 README 只保留：
- 当前真实架构
- 当前真实部署状态
- 当前真实开发主线
- 当前真实功能边界

不再把所有阶段的细节都堆在根文档里。
更细的执行清单、回归表、风险台账和 AI 说明，统一放到各自子文档维护。
