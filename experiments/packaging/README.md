# 目录包隔离检查

入口：`check_package.py --package <目录> --work-directory <源码树外新目录>`，依赖构建机已有的 Pillow / pefile，仅测试工具需要它们。

- 清除 SmartMeet、Qt、Python / Conda 环境覆盖，PATH 仅保留 Windows / System32。
- 核对文件数量、内容摘要、Release/x64 导入及包内运行库，单独加载 RTC 桥接并检查 ABI。
- 含视觉包同时启动两个冻结进程：检查 LLM 禁用、分割掩码尺寸、YOLO 响应，停止一个不干扰另一个，关闭控制管道后正常退出并释放端口。
- UI Automation 检查工作台、紧凑账号弹窗、没有加载指定开发目录的 DLL，以及正常退出；不提交账号、不入会、不使用真实音视频。
- 可用 MSVC Release 配置本目录的 CMake 工程，构建 `smartmeet_package_vision_check.exe` 后以 `--qt-probe <exe>` 传入：临时在包中运行 Qt 控制端，验证实际 `LocalVisionService` 自动拉起两个冻结 helper、独立停止并回收；测试 exe 最终移除，不加入发行包。
- 检查后再次核对包内容未被修改；日志、回执写到源码树外指定目录。`--skip-ui` 只适合无桌面的子集检查，不能写成 UI 验收通过。

这仍是在现有开发机上的隔离启动，不等于新 Windows 机器兼容性、真实设备完整演示、30 分钟长稳或弱网测试。
