#pragma once

// SNSplatsSequence: 高斯泼溅模型序列回放节点。
//
// 读取一组按文件名排序的高斯泼溅模型文件（.ply），按顺序把每一帧的
// splat 数据加载到同一个静态高斯泼溅场景节点中，实现「类动态人物动作」
// 的回放效果。
//
// 关键语义：
//   - 「每帧保持和上一帧相同的位姿」: 节点的 transform 在回放期间不变，
//     序列回放仅替换 splat 几何/颜色数据（position/scale/quaternion/color/SH）。
//     用户可像对待普通 SNSplats 一样在回放期间移动/旋转节点。
//   - 「按用户输入的帧率显示」: 帧推进由独立的 motion::SequencePlayer 按
//     目标 FPS 驱动（见 SplatEditor_update.h），与渲染帧率解耦。
//
// 数据流：
//   discoverFrames() 扫描目录并按文件名排序 -> framePaths。
//   loadFrame(i) 用同步的 GSPlyLoader 路径解析第 i 帧的 Splats（CPU 端
//     numSplatsLoaded == numSplats），再把全部数据一次性 HtoD 上传到 dmng。
//   updateFrame() 由主线程每帧调用：若 targetFrame != currentFrame 且新帧
//     已就绪，则替换 dmng 中的 splat 数据。
//
// 与现有管线的集成：
//   - 继承 SNSplats，渲染管线无需特殊分支（dmng.data 与普通 SNSplats 同构）。
//   - uploadSplats() 中跳过序列节点（类比 SNOrbbec / SNPointCloudBA 的做法），
//     避免增量上传路径与本节点的「整帧替换」语义冲突。
//
// 注：本实现采用主线程同步加载 + 一次性上传的 Lazy 策略。Prefetch 后台
// 线程预取留作后续优化（见 docs/splats_sequence_playback.md §4.1）。

#include <filesystem>
#include <vector>
#include <atomic>
#include <string>
#include <memory>

#include "SNSplats.h"
#include "Splats.h"

struct SNSplatsSequence : public SNSplats {

    // —— 序列元数据 ——
    // 已按文件名排序的帧文件路径。空表示尚未导入序列。
    std::vector<std::filesystem::path> framePaths;

    // 当前已加载并上传到 dmng 的帧索引。-1 表示尚未加载任何帧。
    int currentFrame = -1;

    // 期望播放到的帧索引（由 motion::SequencePlayer 推进）。
    // updateFrame() 检测到 targetFrame != currentFrame 时触发加载。
    int targetFrame = 0;

    // —— 加载状态 ——
    // 后台/主线程加载的帧索引；-1 表示无加载进行中。
    std::atomic<int>  loadingFrame{-1};
    // 新帧 CPU 解析完成、待主线程上传的标志。
    std::atomic<bool> frameParsed{false};

    // 最近一次 loadFrame 的错误信息（空表示成功）。供 UI 显示。
    std::string lastError;

    // 最近一次加载失败的 targetFrame。-1 表示无失败记录。
    // updateFrame() 对同一失败帧不逐渲染帧重试（全量 PLY 解析会卡死主线程），
    // 仅当 targetFrame 变化（播放推进 / 用户再次 seek）时重试。
    int lastFailedFrame = -1;

    // —— 构造 ——
    // 构造一个空序列节点；调用方随后调用 setFrames() 装入帧路径，
    // 或直接用 discoverFrames() 的结果。
    // 不在构造中加载任何帧（避免阻塞）；首帧在第一次 updateFrame() 时加载。
    SNSplatsSequence(std::string name);
    ~SNSplatsSequence();

    // 装入帧路径（已是排序后的）并加载首帧。返回首帧是否成功加载。
    // 调用后 currentFrame 指向首帧（0）或保持 -1（加载失败）。
    bool setFrames(std::vector<std::filesystem::path> paths);

    // 加载第 frameIndex 帧的 Splats（同步，主线程）并一次性上传到 dmng，
    // 替换当前帧数据。成功后 currentFrame = frameIndex。
    // 失败时设置 lastError 并返回 false（dmng 状态保持不变）。
    // 越界或 framePaths 为空时返回 false。
    bool loadFrame(int frameIndex);

    // 主线程每帧调用：若 targetFrame != currentFrame 则触发 loadFrame。
    // 这是 SequencePlayer.targetFrame 与本节点之间的桥接。
    void updateFrame();

    // —— 序列发现 ——
    // 扫描 dirOrPattern（目录路径或含通配符的 glob，如 "frame_*.ply"），
    // 返回按文件名排序的帧路径列表。
    // naturalSort=true 时按「数字段按数值、非数字段按字典序」排序，
    // 处理 frame_1.ply ... frame_10.ply 这类非零填充命名。
    static std::vector<std::filesystem::path>
    discoverFrames(const std::string& dirOrPattern, bool naturalSort = true);

    std::string toString() override { return "SNSplatsSequence"; }

private:
    // 把已解析好的 Splats（CPU 缓冲，numSplatsLoaded == numSplats）
    // 全量上传到 dmng，替换现有数据。处理帧间 splat 数量/SH 配置变化。
    // 调用前须保证 splats 非空且已完全加载。
    void replaceDeviceData(const std::shared_ptr<Splats>& splats);
};
