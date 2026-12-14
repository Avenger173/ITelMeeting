<div align="center">

<h1>ITELMeeting</h1>

<p><strong>让交流、协作与会议记录形成闭环</strong></p>
<p>面向小规模课题组交流的智能音视频协作系统</p>

<p>
<img alt="C++17" src="https://img.shields.io/badge/C%2B%2B-17-00599C?logo=cplusplus&amp;logoColor=white">
<img alt="Qt 6" src="https://img.shields.io/badge/Qt-6-41CD52?logo=qt&amp;logoColor=white">
<img alt="WebRTC" src="https://img.shields.io/badge/Media-WebRTC-333333">
<img alt="Go" src="https://img.shields.io/badge/Backend-Go-00ADD8?logo=go&amp;logoColor=white">
<img alt="Python" src="https://img.shields.io/badge/AI-Python-3776AB?logo=python&amp;logoColor=white">
</p>

<p>
<a href="#核心能力">核心能力</a> ·
<a href="#系统架构">系统架构</a> ·
<a href="#技术栈">技术栈</a> ·
<a href="#快速开始">快速开始</a> ·
<a href="#文档">文档</a>
</p>

</div>

---

## 项目简介

ITELMeeting 将多人音视频交流、屏幕共享、协同白板与基于会议记录的 AI 问答整合进一个 Windows 桌面客户端，帮助参与者交流研究进展，并回顾已经保存的讨论内容。

客户端基于 **C++ / Qt**，业务服务采用 **Go**，通过 **WebRTC + LiveKit SFU** 发布和订阅媒体；独立 Python 服务提供共享语音转写与会议 Agent，本地视觉推理用于虚拟背景和检测增强。

> 本仓库提供源码、部署工具和 [Windows 本地测试包构建方法](./deploy/windows/README.md)，尚无正式公开发行版。AI 回答和语音转写需要人工核对，不应替代正式会议决策。

## 核心能力

| 场景 | 能力 |
| :--- | :--- |
| **工作台与账号** | 加密凭证自动登录、单账号在线限制、个人头像及跨端同步、自定会议码、邀请链接识别；首页和会议窗口可同时使用 |
| **实时交流** | 多人音视频、设备选择、宫格布局与焦点放大、麦克风和摄像头开关 |
| **协同汇报** | 屏幕 / 应用共享、文字聊天、协同白板、主持人及联席会控 |
| **画面与声音** | OpenGL / OpenCV 美颜、单人关键点自然瘦脸/大眼、肤色与清晰度调节、色彩滤镜、人像分割虚拟背景、YOLO 本地检测叠框、RNNoise 麦克风降噪 |
| **记录与回顾** | 本地录制、事件归档，首页按场次查看参与过的会议、聊天/转写、总结/纪要、本人问答及本机录像 |
| **个人会议助手** | 回顾讨论、分析与建议、待确认事项；受控查询会议记录并展示来源，可自愿保存本人私有问答 |
| **共享会议总结** | 主持人 / 联席按需生成主题、进展、决定与未决问题；参会成员按场次浏览版本和来源 |
| **共享纪要整理** | 从摘要起草，人工修改并保存修订；本场成员可读取、导出 Markdown / 文本，支持冲突保护 |
| **运行可靠性** | 业务心跳与重连、媒体准入、重复登录保护、AI/转写故障隔离、异步处理与资源回收 |

**明确的功能边界**

- 共享转写由主持人确认开启；不默认监听会议，不保存原始转写音频。
- 个人问答不广播到房间，不自动成为会议结论；历史保存默认关闭。
- 阶段摘要仅使用公开聊天和转写，与私人问答分开；属于待核对草稿，不是正式纪要。
- 纪要保存表示共享人工整理稿，不代表正式审批；待办负责人、期限和人工新增内容须自行核对。
- 档案按实际参会身份与场次授权；新会议不自动继承旧内容。旧数据只能为可确认的参与者补认权限。
- YOLO 叠框仅用于本地预览；人像分割和视觉处理保留在本机。
- WebRTC 为主媒体链路，旧 RTMP 实现保留用于兼容与对照；不宣称任意弱网下均可流畅使用。

## 系统架构

```mermaid
flowchart LR
    Client["Qt 桌面客户端"]
    Vision["本地视觉推理<br/>人像分割 / YOLO"]
    Gateway["Go 业务入口<br/>认证 / 房间 / 会控 / AI 调度"]
    SFU["LiveKit SFU<br/>WebRTC 音视频"]
    Agent["Python 会议 Agent<br/>受控记录查询"]
    ASR["Python 共享转写<br/>按授权订阅音轨"]
    DB[("MySQL")]
    LLM["大模型 API"]

    Client <-->|本机请求| Vision
    Client <-->|业务消息| Gateway
    Client <-->|媒体轨道| SFU
    Gateway --> Agent
    Gateway --> ASR
    ASR -->|订阅音轨| SFU
    ASR -->|提交转写| Gateway
    Agent -->|只读工具| Gateway
    Agent --> LLM
    Gateway --> DB
```

共享问答与转写服务由服务器托管，通过 Go 的已认证连接使用；Python 内部接口不直接对外开放。大模型密钥仅配置在服务端，本地视觉处理不需要向服务器逐帧上传画面。

## 技术栈

| 层次 | 主要技术 |
| :--- | :--- |
| 桌面客户端 | C++17、Qt 6 Widgets / OpenGL、纹理预览与离屏 Shader / FBO、信号槽、多线程、异步事件 |
| 音视频 | WebRTC、LiveKit SFU / Native SDK、FFmpeg、H.264 / AAC、RTMP 兼容链 |
| 业务与存储 | Go、WebSocket、MySQL、场次隔离与幂等写入 |
| AI 与信号处理 | FastAPI、LLM 工具调用、sherpa-onnx / SenseVoice / Silero VAD、ONNX Runtime、OpenCV、YOLO、RNNoise |
| 构建与部署 | CMake、MSVC 2022、Git、Ubuntu、systemd |

## 快速开始

### 1. 准备服务端

部署 Go / MySQL、LiveKit，以及共享问答和转写服务。开发环境可先使用 Ubuntu 虚拟机，不要求立即购买云服务器。

- [Go 业务与数据库部署](./golangSignaling/deploy/linux/README.md)
- [LiveKit 媒体服务](./deploy/livekit/README.md)
- [共享 AI 服务部署](./deploy/linux/README.md)

### 2. 构建客户端

客户端使用 Windows + MSVC 工具链，需准备 Qt、FFmpeg、OpenCV 与 RTC SDK。依赖与构建方法见 [客户端接入说明](./rtc/README.md)。

首次构建还需按 [依赖说明](./docs/DEPENDENCIES.md) 准备未纳入版本控制的 RNNoise 模型数据。

需要脱离开发环境运行时，可生成 [Release 目录测试包](./deploy/windows/README.md)，按需包含本地视觉运行时；不携带服务器密钥，仍需要可达的服务端。

### 3. 配置并运行

在 `smartmeet.ini` 配置可达的业务和媒体地址；问答默认使用服务器托管模式，本地视觉入口独立配置。开发环境的启动示例见 [运行指南](./docs/RUNNING.md)。

基本使用流程：

**打开工作台 → 登录软件账号 → 自定会议码创建 / 接受邀请加入 → 开启音视频 / 共享 → 按需转写与问答 → 在会议记录中回顾。**

## 安全与数据

- 不向客户端发行包放入平台大模型密钥；真实配置、模型权重及生成数据不纳入源码版本控制。
- 会议 Agent 的工具范围限定为当前获准场次的公开记录，不允许模型执行任意 SQL、文件操作或会议控制。
- 公网部署须使用 HTTPS / WSS，并配置媒体可达性、访问控制与备份；本地联调配置不等同生产安全配置。
- 所选会议片段及问题会发送给配置的大模型供应商，使用前应取得相应授权。
- 应用层私有问答隔离不等于端到端加密；服务器管理员仍可访问存储数据。

## 文档

| 文档 | 内容 |
| :--- | :--- |
| [运行指南](./docs/RUNNING.md) | 环境、启动、服务职责与排障 |
| [客户端与 WebRTC](./rtc/README.md) | 构建、配置和媒体接入 |
| [共享 AI 部署](./deploy/linux/README.md) | 内部服务、密钥配置与进程托管 |
| [AI 接口](./pythonAiService/README.md) | 问答、工具查询与视觉接口 |
| [语音与共享转写](./pythonMeetingService/README.md) | ASR、记录器授权与数据边界 |
| [第三方依赖](./docs/DEPENDENCIES.md) | 来源、许可与模型准备 |
