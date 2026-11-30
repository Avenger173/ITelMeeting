# Windows 原生 WebRTC 原型

独立于 Qt 主工程，验证后续媒体适配层需要的接口：外部 RGBA 视频、48 kHz 单声道 PCM、双向发布/订阅、解码帧回调和 RTC 统计。两个独立进程通过 Ubuntu SFU 通信，不使用摄像头、麦克风或扬声器。

## 1. 构建与运行

下载 [固定版本 SDK](../../deploy/livekit/versions.json) 并解压。在 VS 2022 的 x64 开发者命令行、仓库根目录执行：

```cmd
cmake -S experiments/webrtc_cpp -B build/webrtc/cpp-probe -G Ninja -DCMAKE_BUILD_TYPE=Release -DLIVEKIT_SDK_ROOT=D:/QTcoding/SmartMeet/build/webrtc/sdk/1.13.1/livekit-sdk-windows-x64-1.13.1
cmake --build build/webrtc/cpp-probe -j 2
```

此原型使用 C++17、MSVC 动态 Release 运行库，构建后自动复制 SDK DLL。官方包只含 Release，故当前禁止 Debug 混用；Qt Debug 接入需匹配 SDK/运行库及 STL 调试级别。[微软兼容性说明](https://learn.microsoft.com/en-us/cpp/error-messages/tool-errors/linker-tools-error-lnk2038?view=msvc-170)

先按 [SFU 说明](../../deploy/livekit/README.md) 部署服务、生成测试令牌，再执行：

```powershell
python experiments/webrtc_cpp/run_probe.py --ssh-config "C:\Users\戴尔\.ssh\smartmeet_ubuntu_config" --exe build/webrtc/cpp-probe/smartmeet_rtc_probe.exe --codec vp8
python experiments/webrtc_cpp/run_probe.py --ssh-config "C:\Users\戴尔\.ssh\smartmeet_ubuntu_config" --exe build/webrtc/cpp-probe/smartmeet_rtc_probe.exe --codec h264
```

启动器通过 SSH 在内存中读取临时 JWT，令牌仅放入子进程环境，输出会脱敏。两端通过可靠数据通道确认回调均已就绪后开始发布；测量均完成后再停止轨道与离房，避免启动遗漏和结束占位帧影响统计。

## 2. 验收范围

- 两个独立 C++ 进程分别发布 `320×180@15` 合成画面和 `48 kHz / mono / S16` 测试音频。
- 验证收到的有效画面持续变化、PCM 样本数与音频能量，查询实际编码器及选中 ICE 候选对的 UDP 收发计数。
- `capture_udp.py` 在 Ubuntu 上通过 tcpdump 核对 `7882/UDP` 双向流量，只读取包头；适配当前网卡 `ens33`。
- 当前网络中选中候选可能报告空地址或映射后的端口；已用服务器包头核对实际监听端口，具体映射原因待进一步确认。

Qt 主工程仍走原有 RTMP。摄像头/麦克风、界面显示、音频播放、回声消除、共享、录制、30 分钟连续会议和弱网回归在后续适配阶段验证。SDK 用法参考 [官方文档](https://docs.livekit.io/reference/client-sdk-cpp/)。

## 3. 本轮结果

2026-11-26，Windows / MSVC 2022 / C++17 Release，两个独立进程，每组 12 秒：

| 实际视频编码 | A / B 接收画面 | A / B 接收 PCM 样本 | 无效帧 | 选中传输 |
|---|---|---|---|---|
| VP8 | 178 / 178 | 571680 / 573120 | 0 | UDP |
| H.264 | 178 / 178 | 572160 / 573120 | 0 | UDP |

RTC 统计确认实际编码格式与有效收发字节，服务器包头捕获确认 `7882/UDP` 的双向流量。OpenH264 仍有初始帧率提示，未阻止本轮编码/解码；作为后续设备接入与长稳测试的观察项保留。此结果仅证明独立媒体原型，尚未替换 Qt 主工程。
