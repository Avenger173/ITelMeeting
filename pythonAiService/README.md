# pythonAiService

SmartMeet 的本地 AI 服务。

当前职责：

- A0/A1：AI 助手
- A2：人像分割 `/segment`
- A3：YOLO 检测 `/detect` 与 Qt 本地预览叠框
- D4 共享转写在独立的 [pythonMeetingService](../pythonMeetingService/README.md)，使用 18081，用户测试已通过
- D5：只读会议助手 `/meeting-agent`，通过受控工具查询当前场次记录

---

## 1. 当前接口

- `GET /healthz`
- `POST /assistant`
- `POST /meeting-agent`
- `POST /segment`
- `POST /detect`

---

## 2. 当前边界

当前服务：

- 不直接读取源码仓库
- 不直接查询数据库
- 不直接读取线上服务器实时状态
- 默认用于本地客户端调用，个人助手问答不通过会议信令广播
- 会议模式可经 Go 授权接口读取本场公开聊天/转写；通用/项目模式不会自动读取
- 尚无长期私有问答存储、摘要工作流和纪要编辑导出

当前 `/segment`：

- 已可独立使用
- 已接入 Qt 客户端虚拟背景主线

当前 `/detect`：

- 已接入 Qt 本地预览，提供菜单开关
- 叠框不进入推流；虚拟背景或共享开启时暂停检测

---

## 3. 目录说明

- [main.py](./main.py)
- [ai_service.example.ini](./ai_service.example.ini)：无密钥示例；本机使用不入库的 `ai_service.ini`
- [project_facts.md](./project_facts.md)
- [requirements.txt](./requirements.txt)
- [models/README.md](./models/README.md)

---

## 4. 安装与启动

```powershell
cd D:\QTcoding\SmartMeet\pythonAiService
if (-not (Test-Path .\ai_service.ini)) { Copy-Item .\ai_service.example.ini .\ai_service.ini }
python -m venv .venv
.\.venv\Scripts\activate
pip install -r requirements.txt
python -m uvicorn main:app --host 127.0.0.1 --port 18080
```

---

## 5. 配置文件

配置文件：

- 本机 `ai_service.ini`（Git 忽略）；首次从 [示例](./ai_service.example.ini) 复制，填入本机参数，或用环境变量提供 API Key。已有文件不要覆盖。

主要分段：

- `[assistant]`
  - 助手模式与本地回退策略
- `[llm]`
  - 真实大模型配置
- `[segment]`
  - A2 人像分割模型配置
- `[detect]`
  - A3 YOLO 检测模型配置

支持环境变量覆盖：

```powershell
$env:SMARTMEET_AI_CONFIG="D:\QTcoding\SmartMeet\pythonAiService\ai_service.ini"
$env:SMARTMEET_LLM_API_KEY="你的密钥"
$env:SMARTMEET_SEGMENT_ENABLED="true"
$env:SMARTMEET_SEGMENT_MODEL="D:\QTcoding\SmartMeet\pythonAiService\models\portrait_segmentation.onnx"
$env:SMARTMEET_DETECT_ENABLED="true"
$env:SMARTMEET_DETECT_MODEL="D:\QTcoding\SmartMeet\pythonAiService\models\yolo11n.onnx"
```

---

## 6. 健康检查

```powershell
curl http://127.0.0.1:18080/healthz
```

重点看：

- `llm_ready`
- `segment_ready`
- `detect_ready`
- `segment_note`
- `detect_note`

---

## 7. A2 分割

当前推荐：

- 模型：`portrait_segmentation.onnx`
- 输入：`192x192`
- `output_is_logits=false`

测试 `/segment` 时：

- 输入一张 base64 图片
- 返回一张 PNG mask（base64）

---

## 8. A3 检测

当前推荐模型约定：

- `pythonAiService/models/yolo11n.onnx`

当前 `/detect` 返回：

- 检测框
- 类别 ID
- 类别名
- 置信度

它现在适合做：

- 服务端单独验证
- 模型选择与阈值调试
- Qt 本地预览调试叠框

它现在还不负责：

- 远端视频联动
- OpenGL 叠加

---

## 9. 项目事实文件

[project_facts.md](./project_facts.md) 用来约束 AI 助手回答 SmartMeet 项目事实。

如果这些事实变了，优先更新这份文件，而不是直接改写死在 `main.py` 里的提示词。

---

## 10. 当前状态

- A1：已收口
- A2：已完成第一阶段并接入客户端
- A3：`/detect`、Qt 本地预览叠框与菜单开关已接入
- D4：共享音轨由独立语音服务处理；本服务不直接接收会议音频
- D5 第一小步：已接入当前场次的受控只读工具、来源与取消，待实际模型问答测试

---

## 11. 下一步

以 [开发与部署计划](../docs/毕业设计开发与部署计划.md) 为准：D4 已通过，D5 只读查询待用户测试；后续补私有历史持久化、按需阶段摘要、纪要编辑保存导出，再进行本地联合验收。

个人问答按用户、会议和线程隔离，不广播给其他成员。共享服务可先放在开发电脑，后续按资源部署；与现有视觉服务分离。当前不接入 TTS、主动语音发言或停止播报，详细范围见 [首模块计划](../docs/毕业设计首模块计划.md)。

## 12. D5 只读会议助手

1. **重启 18080 AI 服务**使新接口生效，命令仍使用第 4 节的 uvicorn；18081 是共享转写服务，二者不能替代。
2. 入会后打开 AI 窗口，下拉选择“会议助手（只读）”。可问“最近讨论了什么”“有哪些事项还待确认”；结果显示工具执行与 `[C序号]/[T序号]` 来源、成员、时间及片段。
3. 每次问题先经已认证业务连接申请 5 分钟只读凭据；Go 按当前成员和入会代次验证。凭据不发给模型，离会、清空、重新申请或服务重启后旧授权失效。
4. 模型选择 `read_meeting_records` 查询聊天或转写，程序校验参数；单次最多 4 次工具调用、每次最多 20 条/单条 800 字符。结果标明范围、后续页和截断，不等于读完全部会议。
5. 当前只支持本机 HTTP AI 入口；Go 记录接口为 `/agent/session`、`/agent/records`，只接受 Bearer 凭据，不接受调用方指定房间、用户名或 SQL。业务地址缺省 `http://192.168.16.132:9001`，可通过 `[meeting_agent] backend_url` 或 `SMARTMEET_AGENT_BACKEND_URL` 修改，不从模型参数取地址。

所选公开记录与个人问题会发给已配置的大模型供应商；问答仅返回当前客户端，不进入房间广播或共享记录。当前记忆仅在客户端保留最近 8 条消息，切换用户/场次/模式或清空会重置，没有长期存储。

“取消并清空”会中止客户端请求并撤销后续读权限；已发往模型的请求不保证立即停止计费。服务最多同时执行 2 个任务，单次总预算 180 秒；无模型或工具失败不回退为固定项目答案。来源校验只证明编号来自本次查询，**不保证模型的每个语义判断都正确**，仍需人工核对。

复测见 [会议助手检查](../experiments/meeting_agent/README.md)。工具协议参考 [DeepSeek Chat Completions 文档](https://api-docs.deepseek.com/api/create-chat-completion/)，供应商/模型需支持函数工具调用。
