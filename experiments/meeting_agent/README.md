# 个人会议助手检查

本轮实现 D5 第一小步：只读工具调用、当前场次权限与来源展示。问答不广播、不写共享记录；长期私有历史、摘要工作流和纪要编辑导出后续开发。

## 复测

```powershell
cd pythonAiService
.\.venv\Scripts\python.exe -X utf8 -m unittest discover -s tests -v
```

Go：在 `golangSignaling` 执行 `go test -race ./...`、`go vet ./...`；Windows race 需已有的 MinGW/CGO 环境。

真实 Go/MySQL 联调，在项目根目录执行：

```powershell
.\pythonMeetingService\.venv\Scripts\python.exe -X utf8 .\experiments\meeting_agent\check_agent.py
```

该检查复用已安装 SDK 的测试环境创建两名临时成员，模型由受控响应替代，不使用真实 API Key、不产生模型费用；校验实际查库、引用、私人提问不进入聊天、离会失效。不能据此宣称真实供应商的回答质量或工具兼容性已验收。Ubuntu 可用 `verify_database.py` 核对只写入一条公开测试消息，并清理严格命名的测试数据，不输出正文。

Qt：MSVC x64 环境配置本目录 CMake 工程，Debug 构建并运行 `smartmeet_agent_check.exe`。检查授权→HTTP→来源展示、取消/场次切换、禁止将凭据发送到远程 AI 地址。设置与产物隔离在 D 盘构建目录。

2026-11-30：Go/race/vet、Python 6 项测试、Qt 5 项测试、真实 Go/MySQL 受控模型联调通过；实际模型问答待用户测试。Qt offscreen 测试可能出现字体目录提示，不影响上述断言。
