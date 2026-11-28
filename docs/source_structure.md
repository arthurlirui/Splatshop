# 源码结构说明

> 本文档是 Splatshop 源码的导航地图，帮助开发者快速定位各功能模块。

---

## 1. 顶层目录

```
Splatshop/
├── CMakeLists.txt          — 顶层构建脚本
├── VERSION.txt              — 版本号（单一来源；不能叫 VERSION：会被 NVRTC 当作 C++ <version> 头）
├── README.md               — 项目说明 + 快速上手
├── LICENSE.md              — 许可证
├── environment.yml         — 远程 API Python conda 环境
├── imgui.ini               — ImGui 窗口布局配置
│
├── cmake/                  — CMake 模块化脚本
├── docs/                   — 文档目录
├── include/                — 公共头文件 + 核心数据结构
├── src/                    — C++/CUDA 源代码
├── libs/                   — 第三方库（部分随源码分发，部分需自行下载）
├── remote_api/             — 远程控制 HTTP API (Python/FastAPI)
├── resources/              — 运行时资源（字体、图标、VR 动作绑定）
├── tools/                  — 辅助工具脚本
└── Log/                    — 运行时日志
```

---

## 2. `include/` — 公共头文件

| 文件 | 说明 |
|------|------|
| `Splats.h` | `Splats` 结构体 — 3DGS 模型 SoA 数据（位置/尺度/旋转/颜色/SH/标志） |
| `Points.h` | `PointData` 结构体 — 点云数据 |
| `Mesh.h` | 三角网格数据结构 |
| `Runtime.h` | 全局运行时状态（控件、鼠标事件、计时器、纹理等） |
| `CURuntime.h` | CUDA 运行时工具（设备、上下文、虚拟内存分配） |
| `CudaModularProgram.h` | NVRTC JIT 编译器 — 模块化 CUDA 程序加载与热重载 |
| `CudaVirtualMemory.h` | CUDA 虚拟内存管理 |
| `GLRenderer.h` | OpenGL 渲染器 — GLFW 窗口 + GL 上下文 + 主循环 |
| `OrbitControls.h` | 轨道相机控制器 |
| `DesktopVRControls.h` | 桌面 VR 控制器 |
| `ProxyControls.h` | 代理控制器 |
| `ImageLoader.h` / `.cpp` | 图像加载（stb_image） |
| `Calibration.h` | 标定数据结构 |
| `MouseEvents.h` | 鼠标事件结构 |
| `utils.h` | 通用工具函数 |
| `unsuck.hpp` | 平台无关的工具宏与函数 |
| `unsuck_platform_specific.cpp` | 平台相关实现 |

---

## 3. `src/` — 核心源代码

### 3.1 顶层文件

| 文件 | 说明 |
|------|------|
| `main.cpp` | 程序入口 — CUDA/GL 初始化、场景加载、拖拽回调、主循环 |
| `SplatEditor.h` / `.cpp` | 编辑器主类 — 场景、CUDA 程序、设置、所有子系统协调 |
| `SplatEditor_draw.h` | 渲染绘制逻辑（draw 函数） |
| `SplatEditor_render.h` | 渲染辅助逻辑 |
| `SplatEditor_update.h` | 每帧更新逻辑（update 函数） |
| `settings.h` | 预留（当前为空） |
| `common.h` | 公共包含与类型别名 |
| `HostDeviceInterface.h` | Host/Device 共享的常量、枚举、标志位定义 |
| `ActionHistory.h` | 撤销/重做动作基类与历史栈 |
| `AssetLibrary.h` | 资产库 — 从图层创建可复用资产 |
| `CudaVirtualMemory.h` | CUDA 虚拟内存分配器 |
| `tween.h` | Tween 缓动动画 |
| `math.cuh` | CUDA 数学工具函数 |
| `utils.cuh` | CUDA 工具函数 |

### 3.2 CUDA 内核 (`src/*.cu`)

| 文件 | 说明 |
|------|------|
| `gaussians_rendering.cu` | 3DGS 瓦片化泼溅渲染主内核 |
| `gaussians_rendering_soa.cu` | SoA 布局渲染变体 |
| `gaussians_rendering_bandwidth.cu` | 带宽测试渲染变体 |
| `gaussians_rendering_fragintersection_3dgs.cu` | 片段交集渲染变体 |
| `gaussians_editing.cu` | 笔刷编辑内核（选择/删除/绘制） |

### 3.3 `src/actions/` — 输入动作

每个动作继承 `InputAction`，在激活时接管输入处理。

| 文件 | 说明 |
|------|------|
| `InputAction.h` | 动作基类 |
| `BrushSelectAction.h` | 笔刷选择 |
| `SphereSelectAction.h` | 球形选择 |
| `RectSelectAction.h` | 矩形选择 |
| `SpherePaintAction.h` | 球形笔刷上色 |
| `GizmoAction.h` | 变换 Gizmo（平移/旋转/缩放） |
| `PlaceAssetAction.h` | 资产放置 |
| `ThreePointAlignAction.h` | 三点地面 alignment |
| `VR_BrushSelectAction.h` | VR 笔刷选择 |
| `VR_BrushPaintAction.h` | VR 笔刷绘制 |
| `VR_TransformSelectionAction.h` | VR 变换选择 |
| `VR_PlaceAssetAction.h` | VR 资产放置 |

### 3.4 `src/scene/` — 场景节点

| 文件 | 说明 |
|------|------|
| `Scene.h` | 场景图容器 |
| `SceneNode.h` | 节点基类 |
| `SNSplats.h` | 3DGS splats 节点 |
| `SNRiggedSplats.h` / `.cpp` | 带骨骼绑定的 splats 节点 |
| `SN4DGSSplats.h` / `.cpp` | 4DGS 动态场景节点（LibTorch 变形） |
| `SNPoints.h` | 点云节点 |
| `ProgressivePointData.h` | 渐进式点云渲染数据 |
| `SNPointCloudBA.h` | BA 优化点云节点 |
| `SNTriangles.h` | 三角网格节点 |
| `SNOrbbec.h` | Orbbec RGBD 相机实时点云节点 |
| `SNK4a.h` | K4A RGBD 相机实时点云节点 |
| `ImguiNode.h` | 嵌入式 ImGui 面板节点 |

### 3.5 `src/render/` — 渲染内核

| 文件 | 说明 |
|------|------|
| `render_gaussians.cuh` | 高斯渲染共享头 |
| `render_gaussians_fetchfilter.cuh` | 预过滤阶段 |
| `render_gaussians_points.cuh` | 点渲染阶段 |
| `render_gaussians_solid.cuh` | 实体渲染阶段 |
| `render_gaussians_subsets.cuh` | 子集渲染 |
| `render_heatmap.cuh` | 热力图渲染 |
| `points.cu` | HQS 点云渲染 |
| `progressive_points.cu` | 渐进式点云渲染（Skye 算法） |
| `triangles.cu` | 三角网格渲染 |
| `lines.cu` | 线段渲染 |
| `helpers.cu` | 辅助内核 |

### 3.6 `src/gui/` — ImGui 界面

| 文件 | 说明 |
|------|------|
| `menubar.h` | 菜单栏 |
| `toolbar.h` | 工具栏（动作按钮） |
| `layers.h` | 图层面板 |
| `editing.h` | 编辑设置面板 |
| `assets.h` | 资产库面板 |
| `gettingStarted.h` | 入门指南面板 |
| `settings.h` | 设置面板 |
| `perf.h` | 性能面板 |
| `stats.h` | 统计面板 |
| `debugInfo.h` | 调试信息面板 |
| `dev.h` | 开发者面板 |
| `colorCorrection.h` | 颜色校正面板 |
| `motion.h` | 运动控制面板 |
| `pointcloud.h` | 点云控制面板 |
| `pointcloud_ba.h` | 点云 BA 面板 |
| `remesh.h` | 点云密度优化面板 |
| `saveFile.h` | 保存文件对话框 |
| `beautify.h` | 美化面板 |
| `guivr.h` | VR GUI 面板 |
| `imutils.h` | ImGui 工具函数 |
| `ImguiPage.h` | ImGui 页面容器 |
| `orbbec.h` | Orbbec 相机控制面板 |
| `orbbec_preview.h` | Orbbec 实时预览面板 |
| `orbbec_calibration.h` | Orbbec 内参标定面板 |
| `orbbec_pnp.h` | Orbbec 外参标定面板 |
| `k4a.h` | K4A 相机控制面板 |
| `k4a_preview.h` | K4A 实时预览面板 |
| `k4a_record.h` | K4A 录制/回放面板 |
| `k4a_transform.h` | K4A 坐标变换面板 |

### 3.7 `src/motion/` — 运动控制

| 文件 | 说明 |
|------|------|
| `MotionTypes.h` | 运动类型定义（关键帧、轨道等） |
| `MotionController.h` | 运动控制静态工具类 |
| `Timeline.h` / `.cpp` | 关键帧时间线 |
| `RiggedHumanController.h` / `.cpp` | 骨骼人形控制器 |
| `ProceduralRigSource.h` / `.cpp` | 程序化骨骼生成 |
| `skinning.cu` | CUDA LBS 蒙皮内核 |

### 3.8 `src/remote/` — 远程控制

| 文件 | 说明 |
|------|------|
| `RemoteControlServer.h` / `.cpp` | TCP JSON-RPC 服务器（端口 7654） |
| `FrameStreamer.h` / `.cpp` | WebSocket 视频流服务器（端口 8081） |

### 3.9 `src/loader/` — 文件加载器

| 文件 | 说明 |
|------|------|
| `GSPlyLoader.h` | Gaussian Splatting PLY 加载器 |
| `PointCloudPlyLoader.h` | 点云 PLY 加载器 |
| `SplatsyLoader.h` | Splatsy 格式加载器 |
| `SplatsyFilesLoader.h` | Splatsy 文件目录加载器 |
| `LASLoader.h` | LAS 点云加载器 |
| `BINPointCloudLoader.h` | Skye 二进制点云加载器 |
| `GLBLoader.h` | glTF GLB 网格加载器 |
| `PLYHeightmapLoader.h` | PLY 高度图加载器 |

### 3.10 `src/writer/` — 文件写入器

| 文件 | 说明 |
|------|------|
| `GSPlyWriter.h` | Gaussian Splatting PLY 写入器 |
| `SplatsyWriter.h` | Splatsy 格式写入器 |
| `SplatsyFilesWriter.h` | Splatsy 文件目录写入器 |
| `SplatsyPlyWriter.h` | Splatsy PLY 写入器 |

### 3.11 `src/camera/` — 相机捕获

| 文件 | 说明 |
|------|------|
| `OrbbecCapture.h` / `.cpp` | OrbbecSDK RGBD 相机捕获 |
| `OrbbecTypes.h` | Orbbec 类型定义 |
| `K4aCapture.h` / `.cpp` | K4A Wrapper RGBD 相机捕获 |
| `K4aTypes.h` | K4A 类型定义 |

### 3.12 `src/calibration/` — 相机标定

| 文件 | 说明 |
|------|------|
| `CalibrationStore.h` / `.cpp` | 标定数据存储 |
| `Calibrator.h` / `.cpp` | 内参标定（棋盘格检测） |
| `ExtrinsicCalibrator.h` / `.cpp` | 外参标定（solvePnP）+ 深度矫正 |

### 3.13 `src/remesh/` — 点云优化

| 文件 | 说明 |
|------|------|
| `points_remesh.cu` | 体素网格降采样 CUDA 内核 |

### 3.14 `src/optim/` — 优化

| 文件 | 说明 |
|------|------|
| `PointCloudBA.h` / `.cpp` | 点云 Bundle Adjustment |

### 3.15 `src/update/` — 输入处理

| 文件 | 说明 |
|------|------|
| `inputHandlingDesktop.h` | 桌面键鼠输入处理 |
| `inputHandlingVR.h` | VR 控制器输入处理 |

### 3.16 `src/GPUSorting/` — GPU 排序

Thomas Smith 的 [GPUSorting](https://github.com/b0nes164/GPUSorting) 库，用于高斯按深度排序。

### 3.17 `src/GPUPrefixSums/` — GPU 前缀和

GPUSorting 的依赖库。

### 3.18 平台相关

| 文件 | 说明 |
|------|------|
| `src/win32/GLRenderer_win32.cpp` | Windows GL 上下文创建 |
| `src/win32/OpenVRHelper.cpp` | Windows OpenVR 实现 |
| `src/unix/GLRenderer_linux.cpp` | Linux GL 上下文创建 |
| `src/NOpenVRHelper.h` | NO_OPENVR stub（无 VR 时的空实现） |
| `src/OpenVRHelper.h` | OpenVR 接口声明 |

---

## 4. `remote_api/` — 远程控制 Python 前端

| 文件 | 说明 |
|------|------|
| `server.py` | FastAPI 服务器 — HTTP 端点定义 |
| `splat_client.py` | TCP JSON-RPC 客户端 — 与 C++ 桥接 |
| `config.py` | 配置（环境变量读取） |
| `keymap.py` | GLFW 键名映射 |
| `models.py` | Pydantic 请求/响应模型 |
| `requirements.txt` | pip 依赖 |
| `examples/` | 示例客户端（WebXR VR 客户端等） |

---

## 5. `tools/` — 辅助工具

| 文件 | 说明 |
|------|------|
| `export_4dgs_torchscript.py` | 将 4DGaussians 训练 checkpoint 导出为 TorchScript 包 |

---

## 6. `resources/` — 运行时资源

| 路径 | 说明 |
|------|------|
| `images/symbols.svg` / `.png` / `_16x16.png` / `_32x32.png` | 工具栏图标 |
| `fonts/SpaceGrotesk[wght].ttf` | UI 字体 |
| `spot/` | Spot the Cow 测试模型（Stanford 扫描数据） |
| `vractions/` | VR 动作绑定配置（通用 + Vive 控制器） |

---

## 7. `cmake/` — 构建模块

| 文件 | 提供函数 | 说明 |
|------|---------|------|
| `common.cmake` | `ADD_CUDA`, `ADD_OPENGL`, `ADD_GLM`, `ADD_IMGUI`, `ADD_IMPLOT`, `ADD_IMGUIZMO` | 核心依赖 |
| `glfw.cmake` | — | GLFW 编译 |
| `libtorch.cmake` | `ADD_LIBTORCH` | LibTorch (可选) |
| `orbbec.cmake` | `ADD_ORBBEC` | OrbbecSDK (可选) |
| `k4a.cmake` | `ADD_K4A` | K4A Wrapper (可选) |
| `opencv.cmake` | `ADD_OPENCV` | OpenCV (可选) |

---

## 8. `docs/` — 文档

| 文件 | 说明 |
|------|------|
| `index.md` | 文档索引 |
| `architecture.md` | 系统架构 |
| `build_guide.md` | 构建指南 |
| `source_structure.md` | 源码结构（本文档） |
| `changelog.md` | 版本变更日志 |
| `remote_api.md` | 远程控制 API 参考 |
| `ba_research.md` | Bundle Adjustment 调研 |
| `splattraining.md` | Splat 训练说明 |
| `*.jpg` / `*.gif` | README 配图 |
