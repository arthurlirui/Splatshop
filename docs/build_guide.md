# 构建指南

> 本文档描述 Splatshop 的构建依赖、配置选项和常见问题排查。

---

## 1. 依赖概览

### 1.1 核心依赖（必需）

| 依赖 | 最低版本 | 说明 |
|------|---------|------|
| CUDA Toolkit | 12.4（13.x 已验证） | NVRTC JIT 编译 + Driver API |
| CMake | 3.22 | 构建系统 |
| OpenGL | 4.3+（请求 4.6，失败自动降级） | 渲染上下文 |

### 1.2 平台依赖

| 平台 | 编译器 | 备注 |
|------|--------|------|
| Windows | Visual Studio 2022 (17.10.3+) | 主开发平台 |
| Linux | GCC 14, G++14 | 需设置 CUDA_PATH 和 LD_LIBRARY_PATH |

### 1.3 可选依赖

| 依赖 | 版本 | 功能 | CMake 脚本 |
|------|------|------|-----------|
| LibTorch | 2.6+ (C++ distribution) | 4DGS 动态场景 | `cmake/libtorch.cmake` |
| OrbbecSDK | 2.9.3 | Orbbec RGBD 相机 | `cmake/orbbec.cmake` |
| K4A Wrapper | 2.0.12 | K4A RGBD 相机 | `cmake/k4a.cmake` |
| OpenCV | 4.x | 相机标定 | `cmake/opencv.cmake` |
| OpenVR SDK | — | VR 支持 (SteamVR) | `CMakeLists.txt` 内联 |
| TBB | — | Linux 上线程库 | Linux 必需 |

> **所有可选模块在依赖缺失时静默降级为 no-op stub**，核心编辑器始终可编译。

### 1.4 第三方库（随源码分发）

以下库已包含在 `libs/` 目录下，无需单独安装：

- **GLFW** — 窗口与输入 (`libs/glfw_src/`)
- **GLM** — 数学库 (`libs/glm/`)
- **Dear ImGui** — GUI 框架 (`libs/imgui/`)
- **ImPlot** — 图表控件 (`libs/implot/`)
- **ImGuizmo** — 变换 Gizmo (`libs/ImGuizmo-1.83/`)
- **GPUSorting** — GPU 排序 (`src/GPUSorting/`)
- **GPUPrefixSums** — GPU 前缀和 (`src/GPUPrefixSums/`)
- **stb_image** — 图像加载 (`include/`)

---

## 2. Windows 构建

### 2.1 快速构建

```bash
# 1. 配置（生成 build/SplatEditor.sln）
cmake -B build -S .

# 2. 构建 Release 版本
cmake --build build --config Release --target SplatEditor

# 3. 从仓库根目录运行（重要！）
./build/Release/SplatEditor.exe
```

或用 Visual Studio 打开 `build/SplatEditor.sln`，选择 Release 模式编译。

### 2.2 GPU 推荐

- RTX 4070 或更好
- RTX 5090(D) 已验证

### 2.3 启用可选模块

```bash
# 启用 4DGS（LibTorch）
cmake -B build -S . -DTorch_DIR="C:/libtorch/share/cmake/Torch"

# 启用 Orbbec 相机（需先解压 OrbbecSDK 到 libs/OrbbecSDK/）
# 启用 K4A 相机（需先解压 K4A Wrapper 到 libs/OrbbecSDK_K4A_Wrapper/）
# 启用标定（需安装 OpenCV 并设置 OpenCV_DIR）
```

---

## 3. Linux 构建

```bash
mkdir build && cd build
export CUDA_PATH=/usr/local/cuda-12.4/
cmake -DCUDA_CUDART_LIBRARY=/usr/local/cuda/lib64/libcudart.so ..
make
```

可能需要设置 GCC 14 的库路径：
```bash
export LD_LIBRARY_PATH=~/gcc-14.1.0/x86_64-linux-gnu/libstdc++-v3/src/.libs:$LD_LIBRARY_PATH
```

从仓库根目录运行：
```bash
./build/SplatEditor
```

---

## 4. LibTorch / 4DGS 配置

### 4.1 下载 LibTorch

从 [pytorch.org](https://pytorch.org/get-started/locally/) 下载 C++ 发行版，选择 LibTorch / C++ / 匹配你的 GPU。

| GPU | 推荐 LibTorch |
|-----|--------------|
| RTX 30/40 系列 | LibTorch CUDA 12.4 |
| RTX 5090 (Blackwell) | LibTorch CUDA 12.8 |

### 4.2 安装

```bash
# 解压到 libs/libtorch（CMake 自动检测）
tar -xf libtorch.zip -C libs/

# 配置并构建
cmake -B build -S .
cmake --build build --config Release
```

### 4.3 兼容性

LibTorch 自带 CUDA 运行时库，不依赖系统 CUDA Toolkit。只需 GPU 驱动版本 ≥ LibTorch CUDA 版本。

| 系统 CUDA | GPU | LibTorch |
|-----------|-----|----------|
| 12.4 – 12.7 | RTX 30/40 | cu124 ✅ |
| 12.8+ | RTX 50 | cu128 ✅ |
| 13.x | RTX 5090(D) | cu128 ✅ (驱动向后兼容) |

> 若不使用 4DGS，可重命名 `libs/libtorch` 目录以屏蔽，CMake 自动跳过。

---

## 5. 运行时注意事项

### 5.1 必须从项目根目录运行

程序运行时用相对路径做 CUDA JIT 编译（`./src/gaussians_rendering.cu`）和资源加载（`./resources/...`）。**必须从仓库根目录启动**：

```bash
cd /path/to/Splatshop
./build/Release/SplatEditor.exe
```

### 5.2 CUDA_PATH 必须与编译版本一致

Splatshop 运行时通过 NVRTC 对 `./src/*.cu` 做 JIT 编译，include 路径取自 `CUDA_PATH`。若编译时用 CUDA 13.2 但运行时 `CUDA_PATH` 指向 12.4，会报 cooperative_groups 版本不匹配错误。

```bash
# 确保 CUDA_PATH 与编译时一致
export CUDA_PATH="C:\Program Files\NVIDIA GPU Computing Toolkit\CUDA\v13.2"
```

> 安装新 CUDA Toolkit 时 NVIDIA 安装包可能覆盖 `CUDA_PATH`。多版本共存时请显式确认。

---

## 6. 远程控制 API（Python 前端）

远程控制 API 的 Python 前端独立于 C++ 构建，可使用 conda 或 pip 安装：

```bash
# Option A: conda
conda env create -f environment.yml
conda activate splat-remote

# Option B: pip
pip install -r remote_api/requirements.txt

# 启动 HTTP API
uvicorn remote_api.server:app --host 0.0.0.0 --port 8080
```

详见 [`docs/remote_api.md`](remote_api.md)。

---

## 7. 故障排查

### 7.1 启动闪退 (0xC0000139)

**症状**：立即退出，无错误信息，退出码 `-1073741511`。

**根因**：`build/Release/` 目录下混入了旧版 `OrbbecSDK.dll`，导出表缺少新版入口函数。

**修复**：删除 `build/Release/` 下的旧版 DLL，重新编译。确认 `OrbbecSDK.dll` 版本为 2.9.3。

### 7.2 CUDA / LibTorch 版本不匹配

用系统 CUDA 13.2 的 `nvcc` 编译，运行时加载 LibTorch 自带的 CUDA 12.x 运行时 DLL，可能引发 `0xC0000139`。

**预防**：LibTorch 的 CUDA 版本应与系统 CUDA 主版本一致或向后兼容。不用 4DGS 时可重命名 `libs/libtorch` 目录。

### 7.3 OpenGL 4.6 窗口创建失败

**根因**：旧驱动 / 无独显 / 远程会话无 GL 上下文。

**修复**：已自动降级尝试 4.5/4.4/4.3/4.2/4.1/4.0/3.3。`main` 已加 try/catch 捕获异常并输出到 stderr。

### 7.4 CUDA JIT 编译报错 "file not found"

```
ERROR: file not found: './src/gaussians_rendering.cu'
```

**原因**：未从仓库根目录运行。从根目录启动即可。

---

## 8. CMake 选项参考

| 变量 | 默认 | 说明 |
|------|------|------|
| `Torch_DIR` | — | LibTorch CMake 配置目录 |
| `LIBTORCH_PATH` | — | LibTorch 安装路径（环境变量） |
| `OpenCV_DIR` | — | OpenCV CMake 配置目录 |

所有可选模块采用自动检测策略——SDK 文件存在于 `libs/` 下即启用，否则静默跳过。
