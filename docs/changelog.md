# 变更日志 (Changelog)

> 本项目采用 [语义化版本](https://semver.org/lang/zh-CN/) 规范。
> 版本号定义在仓库根目录的 `VERSION.txt` 文件中，由 CMake 读取并注入为编译定义 `SPLATSHOP_VERSION`。

---

## [0.3.0] — 2026-10-14

### 新增
- 版本管理系统：根目录 `VERSION.txt` 文件作为版本号单一来源，CMake 读取并暴露 `PROJECT_VERSION` 和 `SPLATSHOP_VERSION` 编译定义
- 项目文档体系：`docs/architecture.md`、`docs/build_guide.md`、`docs/source_structure.md`、`docs/changelog.md`、`docs/index.md`

### 变更
- `CMakeLists.txt` `project()` 调用增加 `VERSION` 和 `DESCRIPTION` 字段，从 `VERSION.txt` 文件读取

---

## [0.2.0] — 2026-09 至 2026-10（未打 tag，基于 main 分支开发）

### 新增 — 4DGS 动态场景
- 4D Gaussian Splatting 动态场景加载与交互式播放 (`src/scene/SN4DGSSplats.{h,cpp}`)
- 基于 LibTorch 的 HexPlane + MLP 变形场推理
- 模型导出工具 `tools/export_4dgs_torchscript.py`
- CMake 集成 `cmake/libtorch.cmake`（可选，缺失时静默降级）

### 新增 — 渐进式点云渲染
- Skye 风格渐进式点云渲染器 (`src/render/progressive_points.cu`)，可扩展到数亿点
- 点云加载支持：`.las`、`.bin` (Skye 快速二进制)、点云 `.ply`
- 点云密度优化（体素网格降采样）(`src/remesh/points_remesh.cu`)
- 点云 Bundle Adjustment (`src/optim/PointCloudBA.{h,cpp}`)

### 新增 — 远程控制 API
- C++ TCP JSON-RPC 服务器 (`src/remote/RemoteControlServer.{h,cpp}`)，端口 7654
- Python FastAPI HTTP 前端 (`remote_api/`)
- 场景 Splats 创建/加载/删除/着色 API
- 相机、鼠标、键盘、刚体运动控制端点

### 新增 — 运动控制与骨骼蒙皮
- 关键帧时间线 (`src/motion/Timeline.{h,cpp}`)
- 骨骼人形控制器 (`src/motion/RiggedHumanController.{h,cpp}`)
- CUDA 线性混合蒙皮内核 (`src/motion/skinning.cu`)
- 程序化骨骼生成 (`src/motion/ProceduralRigSource.{h,cpp}`)

### 新增 — VR 远程观看
- VR 远程立体渲染（VIEWMODE_REMOTE_STEREO）
- WebSocket 视频流服务器 (`src/remote/FrameStreamer.{h,cpp}`)，端口 8081
- WebXR 客户端示例 (`remote_api/examples/`)
- 三种姿态空间支持：WebXR / OpenVR / Raw View

### 新增 — Orbbec RGBD 相机集成
- OrbbecSDK 捕获层 (`src/camera/OrbbecCapture.{h,cpp}`)
- 实时点云场景节点 (`src/scene/SNOrbbec.h`)
- 内参标定 (`src/calibration/Calibrator.{h,cpp}`)
- 外参标定 solvePnP + 深度矫正 (`src/calibration/ExtrinsicCalibrator.{h,cpp}`)
- 实时预览、点云显示、标定面板等 GUI
- CMake 集成 `cmake/orbbec.cmake`

### 新增 — K4A Wrapper 相机集成
- K4A 设备捕获 (`src/camera/K4aCapture.{h,cpp}`)
- 实时点云场景节点 (`src/scene/SNK4a.h`)
- 预览、录制/回放、坐标变换面板
- CMake 集成 `cmake/k4a.cmake`

### 新增 — 透视校正高斯
- 支持 [HTGS](https://github.com/nerficg-project/HTGS) 透视校正高斯模型
- 透视校正渲染器 (`SPLATRENDERER_PERSPECTIVE_CORRECT`)

### 修复
- GL 初始化失败诊断输出 + OpenGL 版本自动降级 (4.6→3.3) + main 异常捕获
- 修复 CMake 4.x 与 GLFW 3.3.2 的兼容性问题
- 修复旧版 OrbbecSDK.dll 混入导致的启动闪退 (0xC0000139)
- 修复远程 API 修饰键位掩码范围与鼠标按键事件校验
- GLFW 改用本地源码替代 FetchContent git clone

### 变更
- `.gitignore` 多次更新，不再将 SDK/lib 二进制推送到 GitHub

---

## [0.02f] — 2025-04-11

### 新增
- 透视校正高斯渲染模式
- 球谐 (SH) 评估支持（WIP）
- Hue/Saturation 笔刷模式
- 多种瓦片交集模式

### 修复
- 修复透视校正版本的剔除问题和环可视化
- 修复旧计算能力上的编译错误
- Linux 编译修复

---

## [0.01f] — 2025-03-25

### 初始发布
- 3D Gaussian Splatting 编辑器
- 基于瓦片化的 3DGS 光栅化渲染管线
- CUDA Driver API (NVRTC) JIT 编译 + 热重载
- 撤销/重做
- VR 查看与编辑 (OpenVR/SteamVR)
- 笔刷选择、球形选择、矩形选择
- 平移/旋转/缩放变换
- 笔刷上色
- 图层管理（复制/合并）
- 资产库
- 拖拽加载 `.ply` / `scene.json`
- Dear ImGui + ImPlot + ImGuizmo GUI
- GPUSorting 高斯深度排序
