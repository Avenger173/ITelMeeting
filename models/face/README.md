# 本地人脸关键点资源

在仓库根目录手动运行 `python models/face/fetch_models.py`。约 2.7 MB，两份 ONNX 与上游许可按 `manifest.json` 固定大小/SHA-256 校验；已有不同文件拒绝覆盖。应用不自动联网下载，准备后重开会议。

- 检测：[OpenCV Zoo YuNet 2023mar](https://github.com/opencv/opencv_zoo/tree/48b10fa505aeb51fbd127fc60a5c660040e823b7/models/face_detection_yunet)，上游标注 MIT。固定旧版图以适配当前 OpenCV 4.8，不自动切换模型。
- 稠密点：[MediaPipe Face Mesh 社区 ONNX 转换](https://github.com/yakhyo/mediapipe-face-mesh-onnx/tree/3bdf1e0d100a4c709766c051a0c9e9cdab1fed62)，192×192 RGB、468 点与 presence logit；上游声明 Apache-2.0 并说明 Google/转换来源链。不是 Google 官方 ONNX 发行版，不使用它的自报精度作为本项目精度。
- `mesh-LICENSE.txt`、`yunet-LICENSE.txt` 随下载/客户端资源保留；正式再分发仍需核对完整来源与许可条件。本项目不作任意商业授权保证。

运行时通过 C++ OpenCV DNN 在本机异步处理；不需要 Python 服务，不发送人脸图像给 LLM，不做身份识别。源配置中的模型不进入 Git，发行包使用 `--with-face-effects` 显式包含；缺少/校验失败只暂停轮廓效果，不影响基础美颜/会议。

公开测试图来自 [scikit-image 的 NASA astronaut 样例](https://github.com/scikit-image/scikit-image/blob/v0.22.0/skimage/data/astronaut.png)，仅保存在本机 `build/beauty-assets/`，不随软件分发。测试入口见 [专项说明](../../experiments/beauty/README.md)。
