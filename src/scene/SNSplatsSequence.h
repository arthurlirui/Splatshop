#pragma once

// SNSplatsSequence: 高斯泼溅模型序列回放节点（异步加载版）。
//
// 读取一组按文件名排序的高斯泼溅模型文件（.ply），按顺序把每一帧的
// splat 数据加载到同一个静态高斯泼溅场景节点中，实现「类动态人物动作」
// 的回放效果。
//
// 关键语义：
//   - 「每帧保持和上一帧相同的位姿」: 节点的 transform 在回放期间不变，
//     序列回放仅替换 splat 几何/颜色数据（position/scale/quaternion/color/SH）。
//   - 「按用户输入的帧率显示」: 帧推进由 motion::SequencePlayer 按
//     目标 FPS 驱动，与渲染帧率解耦。
//
// 异步流水线（边渲染边加载）：
//   后台 CPU 线程:  解析 frame[i].ply -> 填 CPU Splats 缓冲（不碰 CUDA）。
//                  通过 ParsedSlot 环形缓冲交付给主线程。
//   主线程 updateFrame(): 若有就绪的 ParsedSlot，发起 cuMemcpyHtoDAsync 到
//                  uploadStream（非阻塞），record uploadEvent；渲染不受影响。
//   主线程 updateFrame(): 若 uploadEvent 完成（cuEventQuery==SUCCESS），
//                  则把上传好的帧切换为 currentFrame（dmng.data 已就绪）。
//   预取: 后台线程总是优先解析 targetFrame，其次 targetFrame+1。
//
// CUDA context 约束：context 绑在主线程，所以后台线程只做 CPU 解析；
// HtoD 由主线程发起（cuMemcpyHtoDAsync，非阻塞流），与渲染并发执行。

#include <filesystem>
#include <vector>
#include <atomic>
#include <string>
#include <memory>
#include <thread>
#include <mutex>
#include <condition_variable>

#include "SNSplats.h"
#include "Splats.h"
#include "SplatsManagement.h"

struct SNSplatsSequence : public SNSplats {

    // —— 序列元数据 ——
    std::vector<std::filesystem::path> framePaths;
    int currentFrame = -1;   // 已上传完成、当前渲染用的帧索引
    int targetFrame = 0;     // 期望播放到的帧索引（由 SequencePlayer 推进）

    // —— 异步加载状态 ——
    // 后台线程正在解析的帧；-1 表示空闲。
    std::atomic<int>  parsingFrame{-1};
    // 主线程正在 HtoD 上传的帧；-1 表示无上传进行中。
    int uploadingFrame = -1;
    // 最近一次错误信息（空表示成功）。供 UI 显示。
    std::string lastError;
    // 失败帧记录（避免对损坏帧逐帧重试）。
    int lastFailedFrame = -1;

    // —— 构造 ——
    SNSplatsSequence(std::string name);
    ~SNSplatsSequence();

    // 装入帧路径并启动后台线程加载首帧。返回首帧是否最终成功
    // （注意：异步模式下首帧加载在后台线程，setFrames 立即返回 true
    //  表示序列已装入；首帧是否真正加载完成由 currentFrame 变为 >=0 标志）。
    bool setFrames(std::vector<std::filesystem::path> paths);

    // 主线程每帧调用：驱动异步流水线（消费就绪帧、发起上传、切换当前帧）。
    void updateFrame();

    // —— 序列发现 ——
    static std::vector<std::filesystem::path>
    discoverFrames(const std::string& dirOrPattern, bool naturalSort = true);

    std::string toString() override { return "SNSplatsSequence"; }

private:
    // —— CPU 环形缓冲（后台线程生产，主线程消费） ——
    struct ParsedSlot {
        std::shared_ptr<Splats> splats;
        int frameIndex = -1;
        bool ready = false;       // 后台线程置位：splats 已填好
        bool consumed = false;    // 主线程置位：已取走
        std::string error;        // 解析失败时的错误信息
    };
    // 2 槽足够：一个被后台填充，一个被主线程上传。
    ParsedSlot slots[2];

    // —— 后台线程 ——
    std::thread parseThread;
    std::mutex mtx;
    std::condition_variable cv;
    std::atomic<bool> shutdown{false};
    // 后台线程下一个要解析的帧（主线程设置）。
    std::atomic<int> nextParseFrame{-1};

    // —— GPU 上传 ——
    // 双缓冲：渲染读 dmng（继承自 SNSplats），异步上传写 dmngShadow。
    // 上传完成（event）后交换 dmng 与 dmngShadow，下一帧渲染即读到新数据。
    // 避免渲染与上传并发写同一缓冲导致撕裂。
    GaussianDataManager dmngShadow;
    CUstream uploadStream = 0;
    CUevent  uploadEvent  = 0;
    // uploadEvent 对应的帧索引；event 完成后该帧成为 currentFrame。
    int pendingUploadFrame = -1;
    // 在飞异步拷贝的 CPU 源缓冲。cuMemcpyHtoDAsync 发起后源内存必须保持
    // 存活直到拷贝完成（event 确认），否则后台解析线程复用该内存会污染
    // 在飞拷贝，上传到 GPU 的 position/scale/color 变成垃圾数据
    // （表现为巨大的白色不透明高斯球）。pollUpload 确认完成后释放。
    std::shared_ptr<Splats> inFlightSplats;

    // —— 内部方法 ——
    void startParseThread();
    void stopParseThread();
    // 后台线程主循环。
    void parseLoop();
    // 主线程：把 CPU Splats 异步上传到 dmng，返回是否已发起上传。
    bool beginUpload(const std::shared_ptr<Splats>& splats, int frameIndex);
    // 主线程：检查上传事件是否完成，完成则切换 currentFrame。
    void pollUpload();
    // 找一个空闲槽（ready==false 或 consumed==true）。
    ParsedSlot* findFreeSlot();
    // 找一个就绪未消费的槽（frameIndex 匹配则优先）。
    ParsedSlot* findReadySlot(int preferredFrame);
};
