# 高斯泼溅模型序列回放 (Splats Sequence Playback)

> 状态：设计稿（Design）
> 关联模块：`src/scene/`、`src/motion/`、`src/gui/motion.h`、`src/SplatEditor_draw.h`、`src/SplatEditor_update.h`

## 1. 目标与范围

读取**一序列高斯泼溅模型**（通常是同一场景/人物在不同时刻的 `.ply` / `.splatsy` 文件），**按文件名排序**后依次加载到一个**静态高斯泼溅场景节点**中，每帧用下一份模型替换当前 splat 数据，从而实现「类动态人物动作」的回放效果。关键约束：

- **每帧保持与上一帧相同的位姿**：即节点 `transform` 在回放期间不变，只替换 splat 几何/颜色数据（`position / scale / quaternion / color / SH`）。不引入骨骼、不引入形变网络。
- **按用户输入的帧率显示**：回放帧率由 UI 输入（FPS），与渲染帧率解耦。
- 不要求所有帧的 splat 数量一致；序列节点需支持「每帧不同 splat 数量」的重新分配。

该功能在实现思路上**最接近现有的 `SN4DGSSplats` + `motion::Timeline` 组合**，但用「逐帧整模型替换」替代「形变网络推理」，因此可大量复用现有渲染管线（`dmng.data` 指针切换、`swapToDeformed/Canonical`、`draw()` 中的 deform 同步点等）。

## 2. 非目标

- 不做帧间插值/形变（如需可后续基于 `Timeline` 的 `InterpMode` 扩展）。
- 不做实时录制成视频（仅回放）。
- 不处理模型间坐标系不一致的对齐问题（假设序列已配准；如需可后续接 `calibration` 模块）。

## 3. 现状与可复用资产

| 资产 | 位置 | 复用方式 |
|---|---|---|
| `SNSplats` + `GaussianDataManager` | `src/scene/SNSplats.h`、`src/SplatsManagement.h` | 序列节点继承 `SNSplats`，复用 `dmng` 的虚拟内存提交/释放 |
| `SN4DGSSplats::swapToDeformed/swapToCanonical` | `src/scene/SN4DGSSplats.cpp` | 「指针切换而非拷贝」的范式：把 `dmng.data` 指向当前帧缓冲，渲染后切回 canonical（或直接常驻当前帧） |
| `motion::Timeline` | `src/motion/Timeline.{h,cpp}` | 复用其 `playing / loop / playhead / duration` 状态机；但本功能以「帧索引」而非「秒」驱动，故用独立的轻量播放器 |
| `SplatEditor_update.h` 中 4DGS 自动推进块 | `src/SplatEditor_update.h:25-` | 模仿「每帧按 dt 推进内部时间」的写法，改为「按目标 FPS 推进帧索引」 |
| `SplatEditor_draw.h` 中 4DGS deform 调度块 | `src/SplatEditor_draw.h:1558-1586` | 模仿「渲染前执行帧更新 + 事件同步」的模式 |
| `GSPlyLoader::load` | `src/loader/GSPlyLoader.h` | 用于加载每帧 `.ply`；`SplatsyLoader` / `SplatsyFilesLoader` 用于 `.splatsy` |
| `gui/motion.h` 的 4DGS 折叠面板 | `src/gui/motion.h:167-285` | 作为新 UI 折叠面板的模板 |

## 4. 架构设计

### 4.1 新节点类型 `SNSplatsSequence`

新增 `src/scene/SNSplatsSequence.{h,cpp}`，继承 `SNSplats`。

```cpp
// src/scene/SNSplatsSequence.h
#pragma once
#include <filesystem>
#include <vector>
#include <atomic>
#include <string>
#include "SNSplats.h"

// 高斯泼溅序列回放节点。
// 加载一组按文件名排序的 splat 文件，每帧把当前帧的 splat 数据
// 写入 dmng.data，复用现有渲染管线。transform 在回放期间保持不变。
struct SNSplatsSequence : public SNSplats {

    // —— 序列元数据 ——
    std::vector<std::filesystem::path> framePaths;   // 已排序的文件路径
    int currentFrame = 0;                            // 当前已加载的帧索引
    int targetFrame  = 0;                            // 期望播放到的帧索引（由播放器推进）

    // —— 加载策略 ——
    enum class LoadPolicy { Eager, Lazy, Prefetch };
    LoadPolicy loadPolicy = LoadPolicy::Prefetch;

    // —— 帧缓冲 ——
    // 当前帧的 Splats 数据（已上传 GPU）。上一帧缓冲在切换前保留，
    // 保证「每帧保持和上一帧相同的位姿」语义：transform 不变，仅数据替换。
    // 为控制显存，默认仅常驻 currentFrame 一帧；Prefetch 模式额外缓存相邻 N 帧。
    int prefetchWindow = 1;

    // —— 线程安全 ——
    // 后台加载线程持有；主线程在 draw() 前消费。复用 SN4DGSSplats 的 event 同步范式。
    std::atomic<bool> frameReady{false};     // 后台线程置位：当前 targetFrame 已就绪
    std::atomic<bool> loadInProgress{false};
    std::atomic<int>  loadingFrame{-1};

    // —— 构造 ——
    // name: 节点名；dirOrPattern: 目录或 glob（如 "frame_*.ply"）。
    SNSplatsSequence(std::string name, const std::string& dirOrPattern);
    ~SNSplatsSequence();

    // —— 帧管理 ——
    // 把第 frameIndex 帧的 splat 数据加载并提交到 dmng（CPU→GPU）。
    // 在主线程或后台线程调用；后台调用时通过 frameReady 通知主线程。
    bool loadFrame(int frameIndex);

    // 主线程每帧调用：若 targetFrame != currentFrame 且 frameReady，则切换。
    void updateFrame();

    // —— 序列发现 ——
    // 扫描目录、按文件名排序，填充 framePaths。
    static std::vector<std::filesystem::path>
    discoverFrames(const std::string& dirOrPattern);

    std::string toString() override { return "SNSplatsSequence"; }
};
```

**设计要点**

1. **位姿保持**：`transform` 由 `SceneNode` 基类持有，本节点不修改它；用户可在回放期间像对待普通 `SNSplats` 一样移动/旋转节点，序列回放只替换 splat 数据。这正满足「每帧保持和上一帧相同的位姿」。
2. **数据替换 vs 指针切换**：
   - 当序列中**所有帧的 splat 数量与 SH 配置一致**时（常见于同一次训练的导出序列），采用 `SN4DGSSplats` 的指针切换范式——为每帧预分配独立缓冲，`dmng.data` 切换指针，零拷贝。
   - 当**帧间数量不一致**时，回退到「重新 `dmng.commit(N)` + 全量上传」。判断在 `loadFrame()` 内完成。
3. **加载策略**：
   - `Eager`：构造时一次性加载所有帧（适合短序列，显存足够时）。
   - `Lazy`：仅按需加载当前帧（显存最省，切换可能有卡顿）。
   - `Prefetch`（默认）：当前帧 + 相邻 `prefetchWindow` 帧驻留，后台线程预取下一帧。这是体感最佳的默认值。
4. **加载线程**：参照 `OrbbecCapture` / `K4aCapture` 的「后台线程 + 主线程消费」范式，后台线程加载 `targetFrame`，主线程在 `draw()` 前检查 `frameReady` 并切换。线程内**不得**触碰 CUDA 上下文（与 `SN4DGSSplats::deform()` 必须在主线程同理）；CPU 端解析 PLY 后，由主线程执行 `cuMemcpyHtoD`。

### 4.2 播放器（独立于 `motion::Timeline`）

`motion::Timeline` 以「秒」为时间轴、按 `dt` 推进。本功能以「帧索引」为轴、按**目标 FPS** 推进，语义不同，故新增轻量播放器而非复用 `Timeline`。

```cpp
// src/motion/SequencePlayer.h
#pragma once
#include "../scene/SNSplatsSequence.h"

namespace motion {

struct SequencePlayer {
    bool playing = false;
    bool loop = false;
    int currentFrame = 0;      // 已显示的帧
    double targetFps = 30.0;   // 用户输入的目标帧率
    double accumulator = 0.0;  // 累积时间，用于按 FPS 推进帧

    // 每渲染帧调用。dt 为自上次调用以来的秒数。
    // 推进 currentFrame 并把目标写入 seq->targetFrame。
    void update(SNSplatsSequence* seq, double dt);

    void play()   { playing = true; }
    void pause()  { playing = false; }
    void stop()   { playing = false; currentFrame = 0; accumulator = 0.0; }
    void seek(SNSplatsSequence* seq, int frame);
};

} // namespace motion
```

**推进逻辑**（`update`）：

```cpp
void SequencePlayer::update(SNSplatsSequence* seq, double dt) {
    if (!playing || !seq || seq->framePaths.empty()) return;

    accumulator += dt;
    double frameInterval = (targetFps > 0.0) ? (1.0 / targetFps) : 1.0;

    while (accumulator >= frameInterval) {
        accumulator -= frameInterval;
        currentFrame++;
        if (currentFrame >= (int)seq->framePaths.size()) {
            if (loop) currentFrame = 0;
            else { currentFrame = (int)seq->framePaths.size() - 1; playing = false; break; }
        }
    }
    seq->targetFrame = currentFrame;
}
```

这样：
- 渲染帧率（如 90 FPS VR / 144 FPS 桌面）与回放帧率（用户输入，如 30 FPS）解耦。
- 即使渲染帧率低于目标回放帧率，`while` 循环也会「跳帧」追赶，保证时间进度正确（丢帧但不丢时序）。

### 4.3 集成点

#### `src/SplatEditor.h`
新增成员与设置项（与 4DGS 并列）：

```cpp
// 在 settings 结构体内，紧邻 show4DGSImportDialog：
bool showSplatsSequenceImportDialog = false;

// 在 SplatEditor 成员区，紧邻 timeline / rigController：
motion::SequencePlayer seqPlayer;
```

并在 `#include` 区加入：
```cpp
#include "./scene/SNSplatsSequence.h"
#include "./motion/SequencePlayer.h"
```

#### `src/SplatEditor_update.h`
在 4DGS 自动推进块之后新增序列推进块：

```cpp
// 高斯泼溅序列回放：按目标 FPS 推进帧索引。
{
    static double lastSeqTime = now();
    double curTime = now();
    double dt = curTime - lastSeqTime;
    lastSeqTime = curTime;

    scene.forEach<SNSplatsSequence>([&](SNSplatsSequence* node) {
        seqPlayer.update(node, dt);
        node->updateFrame();   // 若 targetFrame 就绪则切换
    });
}
```

#### `src/SplatEditor_draw.h`
在 4DGS deform 调度块（约 1558-1586 行）之后新增同步点。由于 `SNSplatsSequence` 直接把数据写入 `dmng.data`（与普通 `SNSplats` 同构），**渲染管线无需特殊分支**——只要保证 `updateFrame()` 的 `cuMemcpyHtoD` 在 staging 之前完成。复用现有 `mainstream` 的事件同步即可：

```cpp
// 序列节点：确保后台/主线程上传完成后再 staging。
bool hasSeq = false;
scene->forEach<SNSplatsSequence>([&](SNSplatsSequence* n) {
    if (n->visible && n->dmng.data.count > 0) hasSeq = true;
});
// hasSeq 时把上传记录到 deformEvent 同一同步链（与 4DGS 共用，避免新增第二条事件）。
```

若 `updateFrame()` 在主线程同步执行 `cuMemcpyHtoD`（非异步），则无需额外事件——这是默认实现路径；仅当引入后台线程异步上传时才需事件桥接。

#### `src/gui/motion.h`
新增折叠面板 **"Splats Sequence Playback"**，置于 "4DGS Dynamic Scene" 之后。UI 包含：

1. **导入对话框** `Import Sequence...`：输入目录或 glob 模式（如 `D:/captures/run_001/frame_*.ply`）。
   - 调用 `SNSplatsSequence::discoverFrames()` 扫描并按文件名排序（`std::sort` 对 `path` 的字典序，自然排序可选）。
   - 创建节点并 `scene.world->children.push_back(node)`、`setSelectedNode`、`Runtime::controls->focus`。
2. **回放控制**：`Play / Pause / Stop / Loop`，复用 `seqPlayer`。
3. **帧率输入**：`ImGui::InputDouble("FPS", &seqPlayer.targetFps, 0.1, 1.0, "%.1f")`，范围建议 1–120。
4. **帧滑块**：`ImGui::SliderInt("frame", &seqPlayer.currentFrame, 0, framePaths.size()-1)`，拖动时调用 `seqPlayer.seek(node, frame)`。
5. **加载策略下拉**：`Eager / Lazy / Prefetch` + `prefetchWindow` 微调。
6. **状态显示**：当前帧 / 总帧数、是否加载中、显存占用（`node->getGpuMemoryUsage()`）。

#### `CMakeLists.txt`
将 `src/scene/SNSplatsSequence.cpp` 与 `src/motion/SequencePlayer.cpp` 加入源文件列表（与 `SN4DGSSplats.cpp`、`Timeline.cpp` 并列）。

### 4.4 文件名排序

`std::filesystem::path` 的默认 `<` 是逐元素字典序，对 `frame_0001.ply, frame_0002.ply, ..., frame_0010.ply` 这类零填充命名天然正确。对**非零填充**命名（`frame_1.ply ... frame_10.ply`）需自然排序。`discoverFrames()` 提供一个开关：

```cpp
static std::vector<fs::path> discoverFrames(const std::string& dirOrPattern, bool naturalSort = true);
```

`naturalSort=true` 时用「数字段按数值比较、非数字段按字典序」的比较器。默认开启，匹配「按文件名读取」的预期。

### 4.5 显存与异常处理

- **显存上限**：Prefetch 模式下驻留帧数为 `1 + 2*prefetchWindow`。若单帧 ~50 MB、window=2，则常驻 ~250 MB，可接受。当帧间 splat 数量不一致且采用「重新 commit」路径时，旧帧缓冲在切换后释放。
- **加载失败**：某帧 PLY 损坏时，`loadFrame()` 返回 `false`，播放器跳过该帧（`currentFrame++` 重试下一帧），并在 UI 显示「frame N load failed」。
- **空序列**：`discoverFrames()` 返回空时，构造函数打印警告并仍创建节点（`dmng.data.count == 0`），渲染管线天然跳过。

## 5. 实现步骤（建议顺序）

1. **`SNSplatsSequence::discoverFrames`** + 自然排序（纯 CPU，可独立单测）。
2. **`SequencePlayer`**（纯逻辑，可用桩节点单测推进/丢帧行为）。
3. **`SNSplatsSequence::loadFrame` + `updateFrame`**：先实现 Lazy 同步路径（主线程 `cuMemcpyHtoD`），跑通端到端。
4. **UI 面板**：导入对话框 + 回放控制 + FPS 输入。
5. **`update.h` / `draw.h` 集成**。
6. **Prefetch 后台线程**（性能优化，最后加）。
7. **CMakeLists** 与冒烟测试：用一个短序列（5–10 帧）验证回放、FPS 控制、位姿保持、loop。

## 6. 验收标准（Success Criteria）

- [ ] 输入一个包含多份 `.ply` 的目录，节点按文件名排序依次显示。
- [ ] `transform` 在回放期间保持不变——拖动节点后回放继续，节点不归位。
- [ ] UI 输入 FPS=10/30/60 时，回放速度肉眼对应（可用日志打印实际帧推进速率核对，误差 < 5%）。
- [ ] 渲染帧率与回放帧率解耦：渲染 144 FPS 时 30 FPS 序列不变成 144 FPS 回放。
- [ ] 非零填充文件名（`1,2,...,10`）按数值顺序而非字典序回放。
- [ ] 帧间 splat 数量不同的序列不崩溃（回退到重新 commit 路径）。
- [ ] 单帧加载失败时跳过并继续，不卡死播放器。

## 7. 与现有动态功能的对比

| 维度 | `SN4DGSSplats` (形变网络) | `SNRiggedSplats` (骨骼蒙皮) | **`SNSplatsSequence` (本设计)** |
|---|---|---|---|
| 动态来源 | LibTorch 形变推理 | LBS 蒙皮 + blendshape | 逐帧整模型替换 |
| 数据来源 | canonical PLY + `.pt` | 单一 PLY + 骨骼 | 序列目录 |
| 帧间插值 | 网络连续输出 | 可插值 | 无（Step） |
| 显存 | canonical + 形变缓冲 | 单模型 | 1 + prefetch |
| 位姿保持 | 节点 transform 不变 | 节点 transform 不变 | 节点 transform 不变 |
| 依赖 | LibTorch (可选) | 无新依赖 | 无新依赖 |

本设计是三者中**实现成本最低、依赖最少**的动态回放方案，适合「已有按帧导出的高斯泼溅模型序列」的直接回放场景。
