#pragma once

// SequencePlayer: 高斯泼溅序列回放播放器。
//
// 以「帧索引」为轴、按用户输入的目标 FPS 推进当前帧，与渲染帧率解耦。
// 每渲染帧调用 update(seq, dt)：累积 dt，按 1/targetFps 间隔推进 currentFrame，
// 并把目标帧写入 seq->targetFrame，由 SNSplatsSequence::updateFrame() 实际加载。
//
// 与 motion::Timeline 的区别：Timeline 以「秒」为时间轴、按 dt 推进并采样
// 关键帧插值；本播放器以「帧索引」为轴、按固定 FPS 步进，无插值（Step 模式），
// 语义上对应「逐帧整模型替换」的回放需求。
//
// 头文件内联实现：逻辑简单，无需独立 .cpp。

#include "../scene/SNSplatsSequence.h"

namespace motion {

struct SequencePlayer {
    bool playing = false;
    bool loop = false;
    int currentFrame = 0;       // 已显示的帧索引
    double targetFps = 30.0;    // 用户输入的目标帧率（帧/秒）
    double accumulator = 0.0;   // 累积时间（秒），用于按 FPS 推进帧

    void play()  { playing = true; }
    void pause() { playing = false; }

    void stop() {
        playing = false;
        currentFrame = 0;
        accumulator = 0.0;
    }

    // 跳转到指定帧。seek 不改变 playing 状态；立即把 targetFrame 写入 seq
    // 以便下一帧 updateFrame() 加载。currentFrame 同步更新，避免 update()
    // 再用旧 currentFrame 推进。
    void seek(SNSplatsSequence* seq, int frame) {
        if (!seq || seq->framePaths.empty()) return;
        int last = (int)seq->framePaths.size() - 1;
        currentFrame = std::clamp(frame, 0, last);
        accumulator = 0.0;
        seq->targetFrame = currentFrame;
    }

    // 每渲染帧调用。dt 为自上次调用以来的秒数（>=0）。
    // 推进 currentFrame 并把目标写入 seq->targetFrame。
    // 渲染帧率高于目标 FPS 时多个渲染帧共用同一序列帧；
    // 渲染帧率低于目标 FPS 时 while 循环「跳帧」追赶，保证时序正确（丢帧不丢时序）。
    void update(SNSplatsSequence* seq, double dt) {
        if (!playing || !seq || seq->framePaths.empty()) return;
        if (dt < 0.0) dt = 0.0;
        // 首次播放时把 currentFrame 对齐到 seq 当前帧，避免从 0 重启。
        if (seq->currentFrame >= 0 && currentFrame != seq->currentFrame) {
            currentFrame = seq->currentFrame;
        }

        accumulator += dt;
        double frameInterval = (targetFps > 0.0) ? (1.0 / targetFps) : 1.0;

        int last = (int)seq->framePaths.size() - 1;
        while (accumulator >= frameInterval) {
            accumulator -= frameInterval;
            currentFrame++;
            if (currentFrame > last) {
                if (loop) {
                    currentFrame = 0;
                } else {
                    currentFrame = last;
                    playing = false;
                    break;
                }
            }
        }
        seq->targetFrame = currentFrame;
    }
};

} // namespace motion
