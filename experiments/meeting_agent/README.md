# 个人会议助手检查

## 阅读与编辑离线检查

从项目根目录启动 MSVC x64 开发环境，确保 Qt 的 `bin` 已在 `PATH`。以下测试使用合成会议数据和本机模拟服务，不用真实账号或付费模型。

```powershell
cmake -S experiments/meeting_agent -B build/webrtc/agent-checks -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_PREFIX_PATH=D:/QT4.9.0/6.9.0/msvc2022_64
cmake --build build/webrtc/agent-checks --parallel 3
Push-Location build/webrtc/agent-checks
try { .\smartmeet_agent_check.exe -o result.txt,txt | Out-Null; Get-Content result.txt } finally { Pop-Location }
```

检查 `ui3-*.png`：小窗设置与输入区不重叠，长回答可滚动，窄窗档案能返回，深色纪要的未保存状态可见。测试还覆盖中文选词、停止后的迟到回复、同会议码不同场次、分页、摘要版本选择和纪要冲突。真实双端仍需确认私人问答不会出现在另一端、共享纪要保存后另一端可读。

## 会议档案与问答收口

工作台修订回归：Python 31 项、Qt 26 项、Go race/vet、真实 MySQL 通过。软件账号一次认证、未入会读取档案、局域网绕过失效代理、重新打开空档案列表刷新、邀请严格解析和正文转义格式均有自动检查。真实 UI 流程验证启动登录、自定会议码、首页/会议并存、关会不登出、重新建会后 RTC 重连、命令行邀请转交及正常退出；不自动启用采集，也不调用收费模型。运行见 [工作台检查](../workbench/README.md)，多人真实音视频和实际回答仍需人工验收。

2026-12-06：Python 30 项、Qt 24 项、Go race/vet 和双 Debug 构建通过。新增真实 MySQL 检查：静默成员、同时间游标分页、撤销、跨场隔离、同一用户本场多段私有对话均可读且不跨账号。首页读档案不自动填入助手记忆；Qt 包含真实独立登录及连接退出检查。

```powershell
.\pythonMeetingService\.venv\Scripts\python.exe -X utf8 .\experiments\meeting_agent\check_archives.py --live-llm
```

使用两个收费合成请求，检查即时回顾、会后生成总结、同房间新场次隔离、无发言成员、私人问答隔离、未参会者拒绝及会后纪要保存；本地联调通过。`verify_archive_database.py --room archive_smoke_<随机值>` 仅核对并清理该次测试。四议题分析另按下方原检查通过，不是所有真实音频理解质量的证明。

新增认证 WebSocket：`archive_list`（`before` 时间 + `before_session` 场次双游标，25 条/页）及 `archive_detail`（`session_id`，`section=overview/chat/transcript/documents/private`；公开记录 `after`，本人私有问答 `before`）。服务端从认证状态取用户；未参与/已撤销不给读。档案的 private 默认跨本场全部个人线程分页，不与会中“恢复最近一段对话”混淆。

总结历史、纪要读写及 summary 类型 `ai_request` 可显式带 `archive=true`；不支持对旧档案私有问答或自动注入当前对话。会中维护仍检查当前主持/联席，会后检查持久化原发起人；来源仍绑定选中场次及公开记录。用户不能只凭房间号取档案。

已实现 D5 的只读工具、本场私有历史、共享阶段摘要和人工纪要编辑/保存/导出。个人问答不广播；共享内容由主持人 / 联席显式操作，实际界面与内容质量仍待集中验收。

## 纪要检查

本轮 Go race/vet、Qt 21 项（含双视觉进程）与两个 Qt Debug 构建通过。升级本地 Go 前已备份 MySQL；存储集成检查通过真实行锁、两名编辑者同时保存仅一方成功、重复请求幂等、同 ID 改正文拒绝和跨场摘要拒绝。Python/ASR 未改动，不重启这两个服务。

```powershell
.\pythonMeetingService\.venv\Scripts\python.exe -X utf8 .\experiments\meeting_agent\check_minutes.py --live-llm
```

只在合成测试场次调用一次收费摘要，后续两次人工修订、读取和重试不调用模型。三成员晚到补读、普通成员只读、冲突保护、私人历史不变及真实数据库检查通过；`verify_minutes_database.py --room minutes_smoke_<输出随机值>` 以 sudo 核对并只清理该次测试。存储检查沿用下方显式 opt-in 的 `TestSummaryMySQL`，同时覆盖摘要与纪要事务。

### 纪要 WebSocket 协议

共同字段 `room`、`session_id`、`request_id`；只面向当前认证成员。模型不参与本协议。

| 请求 / 通知 | 内容 |
|---|---|
| `meeting_minutes_read` | 当前成员读取最新一版；响应 `meeting_minutes`，无纪要时 `record=null` |
| `meeting_minutes_save` | 主持人/联席；`update={base_revision,summary_id,document}`。首次基线为 0，来源摘要须属于本场 |
| `meeting_minutes_saved` | `record={minutes,source}` 与 `cached`；含服务端修订号、编辑者、时间、正文及原摘要快照 |
| `meeting_minutes_updated` | 广播场次及 `revision`，不广播私有对话、请求 ID 或编辑中正文 |

正文 `title` 为 1–120 字；`progress/problems/decisions/tasks/open_questions` 各最多 4000 字、至少一组非空。不得提交编辑者、时间、来源片段等伪造字段。相同请求 ID 仅能重放同一正文及基线；结果不明时保持原请求重试。保存会追加修订，不改原摘要。

失败为 `meeting_minutes_error`，包括 `bad_args`、`minutes_forbidden`、`minutes_conflict`、`minutes_request_conflict`、`minutes_source_unavailable`、`minutes_storage_unavailable` 及成员/场次错误。冲突不覆盖本地编辑，应先导出再刷新人工合并；已提交事务不因断线撤回。导出测试覆盖 D 盘临时文件、UTF-8、草稿状态、来源与覆盖、Markdown HTML/链接转义和非支持扩展名拒绝。

## 阶段摘要检查

Python 27 项、Qt 17 项、Go race/vet 与两个 Qt Debug 构建通过。本地 Ubuntu 已先备份数据库，再升级 Go / Agent，保留私有配置；真实 MySQL 的来源重建、事务失败、幂等保存与场次隔离检查通过。真实模型的合成三成员会议完成生成、迟到补读、普通成员只读、私有内容排除与缓存重试；UI 和实际内容质量仍待用户验收。

```powershell
.\pythonMeetingService\.venv\Scripts\python.exe -X utf8 .\experiments\meeting_agent\check_summary.py --live-llm
```

此命令产生一次收费摘要（可能按预算补查或修复），只发送三条合成公开事实；同请求重试应取缓存。将 `verify_summary_database.py` 上传 Ubuntu，以 sudo 执行 `python3 verify_summary_database.py --room summary_smoke_<输出随机值>`，核对一份共享摘要、一条私人测试问答和三条公开消息，仅清理该次测试及三个随机测试账号，不输出正文。

可选存储集成测试：在有私有配置的 Linux 上，显式设置 `SMARTMEET_TEST_SUMMARY_DB=1` 和 `SMARTMEET_GO_SIGNAL_CONFIG` 后运行 `go test ./internal/storage -run '^TestSummaryMySQL$' -v`。默认跳过真实数据库；开启后仅创建及清理随机 `summary_db_fixture_` 场次。先备份数据库，并使用测试环境，不在繁忙生产库运行。

### 摘要 WebSocket 协议

共同必填 `room`、`session_id`、`request_id`；服务端按当前认证成员和入会代次验证，不接受客户端指定生成者。

| 请求 / 通知 | 内容 |
|---|---|
| `ai_request`，`operation=summary` | 仅主持人 / 联席；`mode=meeting`、32 位 hex `thread_id`、非空 `message`、空 `history`。实际提示由服务端固定，不转发私人输入 |
| `ai_summary` | 同请求 / 场次 / 线程信封；`summary` 含服务端 ID、生成者、时间、模型、四组内容、覆盖与来源；`cached` 表示复用已存版本 |
| `meeting_summary_history` | 任意当前成员可请求；同类型响应 `summaries`，按 ID 降序，最近 5 份；不调用 LLM |
| `meeting_summary_updated` | 仅广播当前场次及摘要 ID，不广播私人提问、线程或模型执行信息 |

生成失败返回 `ai_error`，读取失败返回 `meeting_summary_error`。摘要错误包括 `summary_forbidden`、`summary_insufficient_evidence`、`summary_validation_failed`、`summary_storage_unavailable`；沿用网关忙、频率和超时限制。生成与问答不能在同一客户端并行。编号校验不等同语义事实核验；部分覆盖不代表整场会议。

同一账号 + 入会代次 + 请求 ID 在同场次内幂等；新入会或新请求可能重新推理。取消 / 断线不保证已提交事务回滚，可刷新已存版本；旧场次浏览、修改、删除、定时生成及正式纪要本步未实现。

## 问答质量回归

单一助手回归新增：旧偏好不恢复模式、快捷问题不自动发送、Go 旧模式不调用上游、HTTP 旧接口 410、规则/项目事实加载已移除；会议授权、私有恢复和视觉进程仍需通过原回归。

```powershell
.\pythonMeetingService\.venv\Scripts\python.exe -X utf8 .\experiments\meeting_agent\check_analysis.py --live-llm
```

此命令产生一次收费问答（模型可能按预算追加查询/修复），只使用合成的音视频/岗位/AI 议题，检查来源、主题覆盖、意见与会议结论区分、不捏造百分比；答案和安全状态保存在忽略的 `build/asr/meeting-analysis-evaluation.*`，仍需人工审阅，不是预测正确性证明。测试房间沿用 `quality_smoke_`，可用下方对应清理器严格清理本次房间。

本轮修复见 [质量清单](../../docs/development/meeting-agent-quality.md)。Python 20 项、Qt 13 项、Go race/vet 及两个 Qt Debug 构建通过。覆盖早期事实、固定快照、长会部分覆盖、引用修复/失败、失败不保存不记忆、Markdown 安全展示和来源展开。双视觉进程检查等待两个实例分别就绪，不假设启动同时完成。

```powershell
.\pythonMeetingService\.venv\Scripts\python.exe -X utf8 .\experiments\meeting_agent\check_quality.py --live-llm
```

此命令会调用配置的真实模型 **3 次，产生供应商费用**，仅发送合成聊天。主持人先写 25 条公开测试记录，另一成员晚入会且不发言；验证双方可引用最早事实、覆盖数量、个人追问和问答不混入公开聊天。已在本地 Ubuntu 通过；不证明真实音频 ASR 准确率或所有语义判断正确。

输出测试房间后，将 `verify_quality_database.py` 上传 Ubuntu，以 sudo 执行 `python3 verify_quality_database.py --room quality_smoke_<输出随机值> --cleanup`；仅核对并清理这一个测试房间，不输出正文。旧受控模型检查的清理器 `verify_database.py` 也需显式传 `--room agent_smoke_<输出随机值>`，不批量清理历史测试。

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

## 私有历史复测

2026-12-02 服务恢复补测：Python 11 项、Qt 9 项测试通过；增加新模型参数隔离、供应商错误脱敏、首轮查询约束及未查询/查无记录的区分。新密钥认证、真实 DeepSeek Pro 问答与合成会议的两次工具查询/有效 C1 引用通过（约 14 秒），仅使用合成测试内容；用户实际界面与答案质量仍待验收。

2026-12-02：Go/race/vet、Qt 8 项、Python 助手 6 项和语音 25 项测试通过；两个 Qt Debug 构建通过。更新本地 Linux Go 后，真实 MySQL 的 15 轮测试通过：同线程不同用户隔离、伪造身份无效、重复保存幂等、冲突拒绝、向前分页、同场离会重入恢复、私有内容不进入公开聊天/转写。测试仅用合成问答，不调用收费模型；真实模型及界面仍待用户验收。

```powershell
.\pythonMeetingService\.venv\Scripts\python.exe -X utf8 .\experiments\meeting_agent\check_private_history.py
```

记录输出中的测试房间名，将 `verify_private_database.py` 上传 Ubuntu 后以 sudo 执行 `python3 verify_private_database.py --room private_smoke_<输出的8位随机值>`；它核对真实落库数量，仅清理严格命名的该次测试数据，不输出正文。

### 业务 WebSocket 协议

仅已认证且仍在指定 `room` / `session_id` 的普通成员可调用；所有响应仅回本人，`request_id` 原样关联。

| 请求 | 主要字段 | 响应 |
|---|---|---|
| `assistant_private_save` | `thread_id` / `turn_id`：32 位小写 hex；`question`、`answer`、`provider`、`model` | `assistant_private_saved`：服务端 `id`、线程与轮次 ID |
| `assistant_private_history` | `thread_id` 空则取本人最近线程；`before_id=0` 取最新，否则向前；`limit` 默认 10、上限 10 | `assistant_private_history`：`thread_id`、时间升序 `turns`、`next_before_id`、`has_more` |

共同必填 `room`、`session_id`、`request_id`。服务端忽略调用方的用户名、ID 和时间；问题最多 2000 字符，答案最多 32000 字符，供应商/模型各 128 字节。唯一键为场次+认证用户+轮次，相同轮次/内容重试返回原 ID，改写内容报 `turn_conflict`。失败返回 `assistant_private_save_error` / `assistant_private_history_error` 与 `code`（如 `bad_args`、`not_joined`、`session_mismatch`、`storage_unavailable`）。

保存默认关闭；新对话不删库。历史仅当前场次可取，不提供会后浏览/删除，也不授予 LLM 新工具；存档是用户的个人回答记录，不是经过服务端认证的会议结论。
