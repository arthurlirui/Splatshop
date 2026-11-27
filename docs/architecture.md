# Splatshop 系统架构

> 本文档描述 Splatshop 的整体架构、核心数据结构、渲染/更新管线及模块划分。

---

## 1. 项目定位

**Splatshop** 是一个高效的大型 **3D Gaussian Splatting (3DGS)** 模型编辑器，发表于 Computer Graphics Forum 2025。它支持对高斯泼溅模型进行清理、组装、场景合成和绘制，桌面端最高可编辑 1 亿 splats，VR 模式约 1000 万 splats (RTX 4090)。

**技术栈**：C++23 + CUDA (NVRTC JIT) + OpenGL 4.5 + OpenVR + Dear ImGui，运行时无 Python 依赖。

---

## 2. 应用入口与主循环

入口在 `src/main.cpp`，启动流程：

```
main()
├── initCuda()                         — 创建 CUcontext，检测显存粒度
├── GLRenderer::init()                 — 创建 GLFW 窗口 + OpenGL 上下文
├── SplatEditor::setup()               — 初始化编辑器单例、CUDA 模块、ImGui
├── RemoteControlServer::start(7654)   — 启动远程控制 TCP 桥接（后台线程）
├── FrameStreamer::start(8081)          — 启动 VR 远程视频流 WebSocket 服务器
├── initScene()                        — 加载默认场景 ./splatmodels/scene.json
├── glfwSetDropCallback(...)           — 注册拖拽加载回调
└── GLRenderer::loop(update, render)   — 主循环：每帧调用 editor->update() + editor->render()
```

主循环捕获所有未处理异常并输出到 stderr，防止静默闪退。

---

## 3. SplatEditor 中央控制器

`SplatEditor`（定义于 `src/SplatEditor.h` / `.cpp`）是应用程序的中央枢纽，通过静态单例 `SplatEditor::instance` 访问。

### 3.1 核心成员

| 成员 | 类型 | 职责 |
|------|------|------|
| `scene` | `Scene` | 场景图（root → world / vr / placingContainer） |
| `history` | `vector<shared_ptr<Action>>` | 撤销/重做栈 |
| `assetLibrary` | `AssetLibrary` | 资产库管理 |
| `timeline` | `motion::Timeline` | 关键帧时间线 |
| `rigController` | `motion::RiggedHumanController` | 骨骼蒙皮动画控制器 |
| `ovr` | `OpenVRHelper*` | OpenVR/SteamVR 集成 |
| `remoteStereo` | `RemoteStereoState` | 远程 VR 立体渲染状态 |
| `settings` | 内嵌 struct | 渲染模式、显示开关、笔刷参数等 |
| `state` | 内嵌 struct | 当前动作、悬停对象等运行时状态 |

### 3.2 CUDA 模块化程序

Splatshop 使用 **NVRTC + nvJitLink** 在运行时 JIT 编译 `.cu` 源文件（见 `include/CudaModularProgram.h`），支持热重载——修改 `.cu` 文件后编辑器自动重新编译。

| 程序指针 | 源文件 | 职责 |
|----------|--------|------|
| `prog_gaussians_rendering` | `src/gaussians_rendering.cu` | 3DGS 瓦片化泼溅渲染 |
| `prog_gaussians_editing` | `src/gaussians_editing.cu` | 笔刷选择/删除/绘制 |
| `prog_points` | `src/render/points.cu` | HQS 点云渲染 |
| `prog_progressive_points` | `src/render/progressive_points.cu` | 渐进式点云渲染 (Skye 算法) |
| `prog_points_remesh` | `src/remesh/points_remesh.cu` | 点云密度优化（体素降采样） |
| `prog_triangles` | `src/render/triangles.cu` | 三角网格渲染 |
| `prog_lines` | `src/render/lines.cu` | 线段渲染 |
| `prog_helpers` | `src/render/helpers.cu` | 辅助内核 |
| `prog_skinning` | `src/motion/skinning.cu` | 骨骼线性混合蒙皮 (LBS) |

---

## 4. 场景图与节点系统

### 4.1 Scene 场景图

`Scene`（`src/scene/Scene.h`）维护一棵 `SceneNode` 树，根节点下有三个子树：

```
root
├── world             — 用户场景内容（splats、点云、网格、相机节点等）
├── vr                — VR 专用内容（控制器模型、VR GUI 面板）
└── placingContainer  — 拖拽放置中的临时节点
```

场景图每帧通过 `scene.updateTransformations()` 自顶向下传播局部变换矩阵 `transform` → `transform_global`。

### 4.2 SceneNode 类型层级

`SceneNode`（`src/scene/SceneNode.h`）是所有节点的基类，通过虚函数支持多态。派生节点类型：

| 节点类型 | 头文件 | 说明 |
|----------|--------|------|
| `SNSplats` | `src/scene/SNSplats.h` | 3D 高斯泼溅模型（核心节点） |
| `SNRiggedSplats` | `src/scene/SNRiggedSplats.h` | 带骨骼绑定的 splats（可蒙皮动画） |
| `SN4DGSSplats` | `src/scene/SN4DGSSplats.h` | 4DGS 动态场景节点（LibTorch 变形） |
| `SNPoints` | `src/scene/SNPoints.h` | 点云节点（.las/.bin/.ply） |
| `SNPointCloudBA` | `src/scene/SNPointCloudBA.h` | Bundle Adjustment 优化中的点云 |
| `SNTriangles` | `src/scene/SNTriangles.h` | 三角网格节点（.glb） |
| `SNOrbbec` | `src/scene/SNOrbbec.h` | Orbbec RGBD 相机实时点云 |
| `SNK4a` | `src/scene/SNK4a.h` | K4A Wrapper RGBD 相机实时点云 |
| `ImguiNode` | `src/scene/ImguiNode.h` | 嵌入式 ImGui 面板节点（VR 中渲染 GUI） |

### 4.3 Splats 数据结构

`Splats`（`include/Splats.h`）是 3DGS 模型的核心数据载体，采用 SoA (Structure of Arrays) 布局：

| 缓冲区 | 内容 | 说明 |
|--------|------|------|
| `position` | `vec3 × N` | 高斯中心位置 |
| `scale` | `vec3 × N` | 高斯尺度 |
| `rotation` | `quat × N` | 高斯旋转 |
| `color` | `vec4 × N` | 颜色 + 不透明度 |
| `SHs` | `float × N × SH系数` | 球谐系数（当前未使用） |
| `flags` | `uint32 × N` | 选中/删除/脏标记等位标志 |

---

## 5. 渲染管线

每帧在 `SplatEditor::render()` → `draw()` 中执行：

```
Step 0: 骨骼蒙皮调度
    rigController.dispatchSkinning(scene)  — SNRiggedSplats 节点

Step 1: 4DGS 变形
    for each SN4DGSSplats:
        node->deform(t)          — LibTorch 正向传播
        node->swapToDeformed()   — 交换到变形输出指针

Step 2: 收集可渲染节点
    scene.forEach<SNSplats>
    scene.forEach<SNPoints>
    scene.forEach<SNTriangles>

Step 3: 逐 RenderTarget 并行渲染（每个目标独立 CUDA 流）
    3a. 等待变形事件完成
    3b. 清空帧缓冲
    3c. 点云渲染:
        ├── HQS 路径: atomicMin 深度 + atomicAdd 颜色
        └── Progressive 路径: 4 阶段流水线（重投影 + 预算填充）
    3d. 3DGS 瓦片渲染:
        预过滤 → 排序 → 瓦片分配 → 正向渲染 → EDL 后处理
    3e. 三角形渲染

Step 4: 恢复 4DGS 规范态
    node->swapToCanonical()
```

### 5.1 3DGS 瓦片渲染

3DGS 渲染采用经典的瓦片化光栅化管线（`src/gaussians_rendering.cu`），流程为：
1. **预过滤** — 视锥剔除 + 尺寸剔除，输出可见 splat 列表
2. **排序** — 按 depth 排序（使用 GPUSorting 库，`src/GPUSorting/`）
3. **瓦片分配** — 将 splats 分配到屏幕空间瓦片（16×16 或 8×8）
4. **正向渲染** — 逐瓦片 alpha 混合
5. **EDL 后处理** — Eye-Dome Lighting 深度着色

支持两种渲染器：
- `SPLATRENDERER_3DGS` — 标准 3DGS
- `SPLATRENDERER_PERSPECTIVE_CORRECT` — 透视校正高斯（HTGS）

### 5.2 渐进式点云渲染

`src/render/progressive_points.cu` 实现了 Skye 风格的渐进式渲染器，可扩展到数亿点：
- **重投影**：将上一帧可见点重投影到当前帧
- **预算填充**：每帧填充固定/自适应预算的新点
- **逐像素索引图**：`indexImage` 记录每像素对应的点

---

## 6. 更新管线

每帧 `SplatEditor::update()` 执行（定义于 `src/SplatEditor_update.h`）：

```
① cuCtxSynchronize()
② 窗口标题 FPS 更新
③ TWEEN::update()                 — Tween 动画推进
④ timeline.update(scene, dt)      — 关键帧时间线
⑤ 4DGS 自动回放（无轨道时）
⑥ rigController.update(scene)     — 骨骼姿态更新
⑦ ImGui 新帧
⑧ Runtime::timings.newFrame()     — 滑动窗口计时重置
⑨ scene.updateTransformations()   — 变换传播
⑩ 重置每帧计数器
⑪ 构建 CommonLaunchArgs
⑫ 零初始化设备状态
⑬ uploadSplats() / uploadPoints() — 异步加载上传
⑭ Orbbec/K4A 实时上传             — RGBD 相机帧就绪
⑮ VR 姿态更新 (OpenVR)
⑯ RemoteStereo 视图设置           — 3 种姿态空间
⑰ inputHandling()                 — 输入分发（桌面/VR）
⑱ 异步线段上传
```

---

## 7. 输入与动作系统

### 7.1 输入处理

输入处理分两条路径（`src/update/`）：
- `inputHandlingDesktop.h` — 桌面键鼠输入
- `inputHandlingVR.h` — VR 控制器输入

### 7.2 动作系统

用户交互通过 `InputAction`（`src/actions/InputAction.h`）抽象为"动作"。每个动作有 `update()`（每帧调用）和 `makeToolbarSettings()`（工具栏 UI）。动作在激活期间接管输入，右键取消。

| 动作 | 文件 | 说明 |
|------|------|------|
| `BrushSelectAction` | `src/actions/BrushSelectAction.h` | 笔刷选择 |
| `SphereSelectAction` | `src/actions/SphereSelectAction.h` | 球形选择 |
| `RectSelectAction` | `src/actions/RectSelectAction.h` | 矩形选择 |
| `SpherePaintAction` | `src/actions/SpherePaintAction.h` | 球形笔刷上色 |
| `GizmoAction` | `src/actions/GizmoAction.h` | 变换 Gizmo（平移/旋转/缩放） |
| `PlaceAssetAction` | `src/actions/PlaceAssetAction.h` | 资产放置 |
| `ThreePointAlignAction` | `src/actions/ThreePointAlignAction.h` | 三点对齐 |
| `VR_BrushSelectAction` | `src/actions/VR_BrushSelectAction.h` | VR 笔刷选择 |
| `VR_BrushPaintAction` | `src/actions/VR_BrushPaintAction.h` | VR 绘制 |
| `VR_TransformSelectionAction` | `src/actions/VR_TransformSelectionAction.h` | VR 变换 |
| `VR_PlaceAssetAction` | `src/actions/VR_PlaceAssetAction.h` | VR 资产放置 |

### 7.3 撤销/重做

所有可撤销操作封装为 `Action` 对象（`src/ActionHistory.h`），压入 `history` 栈。`Ctrl+Z` 撤销，`Ctrl+Y` 重做。

---

## 8. 远程控制 API

Splatshop 提供进程外 HTTP API，将编辑器暴露给外部程序：

```
远程客户端 (HTTP)  ──►  remote_api/ (FastAPI, Python)  ──►  TCP JSON-RPC :7654  ──►  Splatshop C++ (RemoteControlServer)
```

- **C++ 侧**（`src/remote/RemoteControlServer.{h,cpp}`）：内置于 `SplatEditor.exe`，监听 TCP 7654，通过 `schedule()` 事件队列派发到主线程。
- **Python 侧**（`remote_api/`）：FastAPI 服务器，将 HTTP 请求转为 JSON-RPC 调用。
- **视频流**（`src/remote/FrameStreamer.{h,cpp}`）：WebSocket 服务器（端口 8081），推送编码后的立体帧到 VR 客户端。

详见 [`docs/remote_api.md`](remote_api.md)。

---

## 9. 运动控制与骨骼蒙皮

- `motion::Timeline`（`src/motion/Timeline.h`）— 关键帧时间线，支持刚体对象的平移/旋转/缩放动画
- `motion::RiggedHumanController`（`src/motion/RiggedHumanController.h`）— 骨骼人形控制器
- `motion::MotionController`（`src/motion/MotionController.h`）— 运动控制静态工具类
- `src/motion/skinning.cu` — CUDA 线性混合蒙皮 (LBS) 内核
- `ProceduralRigSource`（`src/motion/ProceduralRigSource.h`）— 程序化骨骼生成

---

## 10. RGBD 相机集成

Splatshop 集成了两套 RGBD 相机 SDK，均为可选模块（找不到 SDK 时静默降级为 stub）：

### 10.1 Orbbec (OrbbecSDK)

- 捕获层：`src/camera/OrbbecCapture.{h,cpp}` — SDK 管线 + 轮询线程
- 场景节点：`src/scene/SNOrbbec.h` — 实时点云节点
- 标定：`src/calibration/` — 内参标定 + 外参 solvePnP + 深度矫正
- GUI：`src/gui/orbbec.h` 系列 — 实时预览、点云显示、标定面板
- CMake：`cmake/orbbec.cmake`

### 10.2 K4A Wrapper

- 捕获层：`src/camera/K4aCapture.{h,cpp}` — K4A 设备 + 轮询线程
- 场景节点：`src/scene/SNK4a.h` — 实时点云节点
- GUI：`src/gui/k4a.h` 系列 — 预览、录制/回放、坐标变换
- CMake：`cmake/k4a.cmake`

---

## 11. 4DGS 动态场景

Splatshop 支持加载和交互式播放 4D Gaussian Splatting 动态场景（来自 [hustvl/4DGaussians](https://github.com/hustvl/4DGaussians)）：

- **规范高斯**（Canonical Gaussians）— 标准 `.ply` 文件
- **变形场**（Deformation field）— HexPlane + MLP，通过 LibTorch 在 GPU 上推理

变形每帧计算一次（时间未变时缓存），输出变形后的位置/尺度/旋转，送入现有 3DGS 光栅化器。

关键文件：
- `src/scene/SN4DGSSplats.{h,cpp}` — 4DGS 场景节点
- `cmake/libtorch.cmake` — LibTorch 集成（可选）
- `tools/export_4dgs_torchscript.py` — 模型导出工具

---

## 12. 模块依赖关系

```
main.cpp
  └── SplatEditor (单例)
        ├── Scene ── SceneNode 层级
        │     ├── SNSplats ── Splats (SoA 数据)
        │     ├── SNPoints ── PointData
        │     ├── SN4DGSSplats ── LibTorch (可选)
        │     ├── SNRiggedSplats ── motion::RiggedHumanController
        │     ├── SNOrbbec ── camera/OrbbecCapture (可选)
        │     └── SNK4a ── camera/K4aCapture (可选)
        ├── CudaModularProgram × 9 (NVRTC JIT)
        ├── OpenVRHelper (可选, Windows)
        ├── RemoteControlServer (TCP :7654)
        ├── FrameStreamer (WebSocket :8081)
        ├── InputAction 系统
        ├── AssetLibrary
        └── motion::Timeline
```

---

## 13. 构建系统

项目使用 CMake 3.22+，所有第三方依赖通过 `cmake/` 下的模块化脚本管理：

| 脚本 | 提供的函数 | 说明 |
|------|-----------|------|
| `cmake/common.cmake` | `ADD_CUDA`, `ADD_OPENGL`, `ADD_GLM`, `ADD_IMGUI`, `ADD_IMPLOT`, `ADD_IMGUIZMO` | 核心依赖 |
| `cmake/libtorch.cmake` | `ADD_LIBTORCH` | LibTorch (4DGS，可选) |
| `cmake/orbbec.cmake` | `ADD_ORBBEC` | OrbbecSDK (可选) |
| `cmake/k4a.cmake` | `ADD_K4A` | K4A Wrapper (可选) |
| `cmake/opencv.cmake` | `ADD_OPENCV` | OpenCV 标定 (可选) |
| `cmake/glfw.cmake` | — | GLFW 窗口/输入 |

所有可选模块在依赖缺失时静默降级为 no-op stub，保证核心编辑器始终可编译。

详见 [`docs/build_guide.md`](build_guide.md)。
