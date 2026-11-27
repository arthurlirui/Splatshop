# Splatshop 文档索引

> **Splatshop** — Efficiently Editing Large Gaussian Splat Models
> Paper: [Computer Graphics Forum 2025](https://diglib.eg.org/bitstream/handle/10.1111/cgf70214/cgf70214.pdf)

当前版本：**0.3.0**（见根目录 `VERSION` 文件）

---

## 文档目录

| 文档 | 说明 |
|------|------|
| [系统架构](architecture.md) | 整体架构、核心数据结构、渲染/更新管线、模块划分 |
| [构建指南](build_guide.md) | 依赖说明、Windows/Linux 构建步骤、可选模块配置、故障排查 |
| [源码结构](source_structure.md) | 源代码导航地图，按目录逐一说明每个文件的职责 |
| [变更日志](changelog.md) | 版本历史与变更记录 |
| [远程控制 API](remote_api.md) | HTTP API 端点参考、WebRTC 集成指南 |
| [BA 调研](ba_research.md) | Bundle Adjustment 调研文档 |
| [Splat 训练](splattraining.md) | 高斯泼溅模型训练说明 |

---

## 快速概览

Splatshop 是一个纯 C++/CUDA 的 3D 高斯泼溅编辑器，发表于 CGF 2025。它支持：

- **桌面端**最高 1 亿 splats 的编辑，**VR 模式**约 1000 万 splats (RTX 4090)
- 撤销/重做、笔刷/球形/矩形选择、变换、绘制、图层管理
- VR 查看与编辑 (OpenVR/SteamVR)
- CUDA Driver API (NVRTC) JIT 编译 + 热重载
- 4DGS 动态场景加载与播放 (LibTorch)
- 渐进式点云渲染（数亿点）+ 点云密度优化
- HTTP 远程控制 API + VR 远程观看 (WebXR)
- 运动控制与骨骼蒙皮动画
- Orbbec / K4A RGBD 相机实时集成 + 标定

### 技术栈

| 层级 | 技术 |
|------|------|
| 语言 | C++23, CUDA (NVRTC JIT) |
| 图形 | OpenGL 4.5+ (桌面) + OpenVR (VR) |
| 深度学习 | LibTorch 2.6+ (4DGS 变形网络，可选) |
| GUI | Dear ImGui + ImPlot + ImGuizmo |
| 数学 | GLM |
| 构建 | CMake 3.22+ |
| 平台 | Windows (VS 2022) / Linux (GCC 14) |

---

## 快速开始

```bash
# 构建（Windows）
cmake -B build -S .
cmake --build build --config Release --target SplatEditor

# 从仓库根目录运行（重要！）
./build/Release/SplatEditor.exe
```

详见 [构建指南](build_guide.md)。

---

## 项目结构

```
Splatshop/
├── CMakeLists.txt       构建脚本（读取 VERSION）
├── VERSION              版本号（单一来源）
├── README.md            项目说明
├── cmake/               CMake 模块化脚本
├── docs/                本文档目录
├── include/             公共头文件
├── src/                 C++/CUDA 源代码
├── libs/                第三方库
├── remote_api/          远程控制 Python 前端
├── resources/           运行时资源
└── tools/               辅助工具
```

详见 [源码结构](source_structure.md)。

---

## 版本管理

- 版本号存储在根目录 `VERSION` 文件中，格式为 `MAJOR.MINOR.PATCH`
- CMake 在配置时读取该文件，设置 `PROJECT_VERSION` 并注入编译定义 `SPLATSHOP_VERSION`
- 变更记录见 [变更日志](changelog.md)
- 历史版本 tag：`v0.01f` (2025-03-25), `v0.02f` (2025-04-11)
