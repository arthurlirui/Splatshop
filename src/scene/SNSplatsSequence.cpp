// SNSplatsSequence implementation (async load + render concurrent).
//
// 后台 CPU 线程解析 PLY，主线程 cuMemcpyHtoDAsync 上传到非阻塞流，
// 与渲染并发。CUDA context 绑主线程，后台线程不碰 CUDA。

#include "SNSplatsSequence.h"

#include <algorithm>
#include <regex>
#include <print>
#include <format>

#include "unsuck.hpp"
#include "CURuntime.h"
#include "loader/GSPlyLoader.h"

namespace fs = std::filesystem;

// ---------------------------------------------------------------------------
// 自然排序比较器
// ---------------------------------------------------------------------------
static bool naturalLess(const std::string& a, const std::string& b) {
    static const std::regex numRe("(\\d+)|(\\D+)");
    std::sregex_iterator itA(a.begin(), a.end(), numRe);
    std::sregex_iterator itB(b.begin(), b.end(), numRe);
    std::sregex_iterator end;
    for (; itA != end && itB != end; ++itA, ++itB) {
        const std::string& sa = itA->str();
        const std::string& sb = itB->str();
        bool aNum = std::isdigit(static_cast<unsigned char>(sa[0]));
        bool bNum = std::isdigit(static_cast<unsigned char>(sb[0]));
        if (aNum && bNum) {
            unsigned long long va = std::stoull(sa);
            unsigned long long vb = std::stoull(sb);
            if (va != vb) return va < vb;
            if (sa.size() != sb.size()) return sa.size() < sb.size();
            if (sa != sb) return sa < sb;
        } else if (aNum != bNum) {
            return aNum;
        } else {
            if (sa != sb) return sa < sb;
        }
    }
    return itA == end && itB != end;
}

static bool naturalPathLess(const fs::path& a, const fs::path& b) {
    return naturalLess(a.filename().string(), b.filename().string());
}

// ---------------------------------------------------------------------------
// 同步 PLY 解析（纯 CPU，可安全在后台线程运行）。
// 返回的 Splats 满足 numSplatsLoaded == numSplats。
// ---------------------------------------------------------------------------
static shared_ptr<Splats> loadPlySync(const std::string& path) {
    auto header = GSPlyLoader::readHeader(path);
    if (header.numSplats <= 0 || header.bytesPerSplat <= 0) {
        return nullptr;
    }

    int64_t numSHBytes = header.numSHCoefficients * sizeof(float);

    shared_ptr<Splats> splats = make_shared<Splats>();
    splats->name = fs::path(path).filename().string();
    splats->numSplats         = header.numSplats;
    splats->numSplatsLoaded   = 0;
    splats->bytesPerSplat     = header.bytesPerSplat;
    splats->headerSize        = header.headerSize;
    splats->numSHCoefficients = header.numSHCoefficients;
    splats->shDegree          = header.shDegree;
    splats->position = make_shared<Buffer>(header.numSplats * sizeof(vec3));
    splats->scale    = make_shared<Buffer>(header.numSplats * sizeof(vec3));
    splats->rotation = make_shared<Buffer>(header.numSplats * sizeof(vec4));
    splats->color    = make_shared<Buffer>(header.numSplats * 8llu);
    splats->SHs      = make_shared<Buffer>(header.numSplats * numSHBytes);

    int64_t batchSize = 100'000;
    Buffer buffer(batchSize * header.bytesPerSplat);

    for (int64_t i = 0; i < header.numSplats; i++) {
        if (i % batchSize == 0) {
            uint64_t start = header.headerSize + 1 + i * header.bytesPerSplat;
            uint64_t remaining = (header.numSplats - i) * header.bytesPerSplat;
            uint64_t batchByteSize =
                std::min(remaining, uint64_t(batchSize * header.bytesPerSplat));
            readBinaryFile(path, start, batchByteSize, buffer.data);
        }
        uint64_t srcOffset = (i % batchSize) * header.bytesPerSplat;

        { // POSITION
            auto pos = glm::vec4(
                buffer.get<float>(srcOffset + header.OFFSETS_POSITION + 0llu),
                buffer.get<float>(srcOffset + header.OFFSETS_POSITION + 4llu),
                buffer.get<float>(srcOffset + header.OFFSETS_POSITION + 8llu),
                1.0);
            splats->min.x = min(splats->min.x, pos.x);
            splats->min.y = min(splats->min.y, pos.y);
            splats->min.z = min(splats->min.z, pos.z);
            splats->max.x = max(splats->max.x, pos.x);
            splats->max.y = max(splats->max.y, pos.y);
            splats->max.z = max(splats->max.z, pos.z);
            splats->position->set(pos.x, 12llu * i + 0llu);
            splats->position->set(pos.y, 12llu * i + 4llu);
            splats->position->set(pos.z, 12llu * i + 8llu);
        }
        { // SCALE
            float sx = exp(buffer.get<float>(srcOffset + header.OFFSETS_SCALE + 0llu));
            float sy = exp(buffer.get<float>(srcOffset + header.OFFSETS_SCALE + 4llu));
            float sz = exp(buffer.get<float>(srcOffset + header.OFFSETS_SCALE + 8llu));
            splats->scale->set(sx, 12 * i + 0llu);
            splats->scale->set(sy, 12 * i + 4llu);
            splats->scale->set(sz, 12 * i + 8llu);
        }
        { // ROTATION
            float w = buffer.get<float>(srcOffset + header.OFFSETS_ROTATION +  0llu);
            float x = buffer.get<float>(srcOffset + header.OFFSETS_ROTATION +  4llu);
            float y = buffer.get<float>(srcOffset + header.OFFSETS_ROTATION +  8llu);
            float z = buffer.get<float>(srcOffset + header.OFFSETS_ROTATION + 12llu);
            float length = sqrt(x * x + y * y + z * z + w * w);
            glm::quat q;
            if (length > 1e-20f) {
                q = glm::quat(w / length, x / length, y / length, z / length);
            } else {
                q = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
            }
            splats->rotation->set(q.w, 16 * i +  0llu);
            splats->rotation->set(q.x, 16 * i +  4llu);
            splats->rotation->set(q.y, 16 * i +  8llu);
            splats->rotation->set(q.z, 16 * i + 12llu);
        }
        { // COLOR
            float r = buffer.get<float>(srcOffset + header.OFFSETS_DC + 0llu);
            float g = buffer.get<float>(srcOffset + header.OFFSETS_DC + 4llu);
            float b = buffer.get<float>(srcOffset + header.OFFSETS_DC + 8llu);
            const float CO = 0.28209479177387814f;
            r = clamp(0.5f + CO * r, 0.0f, 1.0f);
            g = clamp(0.5f + CO * g, 0.0f, 1.0f);
            b = clamp(0.5f + CO * b, 0.0f, 1.0f);
            splats->color->set<uint16_t>(clamp(65536.0f * r, 0.0f, 65535.0f), 8llu * i + 0llu);
            splats->color->set<uint16_t>(clamp(65536.0f * g, 0.0f, 65535.0f), 8llu * i + 2llu);
            splats->color->set<uint16_t>(clamp(65536.0f * b, 0.0f, 65535.0f), 8llu * i + 4llu);
        }
        if (splats->SHs && header.numSHCoefficients > 0) {
            for (int j = 0; j < header.numSHCoefficients / 3; j++) {
                int64_t numVec3s = header.numSHCoefficients / 3;
                float a = buffer.get<float>(srcOffset + header.OFFSETS_SHs + 4 * (0 * numVec3s + j));
                float b = buffer.get<float>(srcOffset + header.OFFSETS_SHs + 4 * (1 * numVec3s + j));
                float c = buffer.get<float>(srcOffset + header.OFFSETS_SHs + 4 * (2 * numVec3s + j));
                splats->SHs->set<float>(a, numSHBytes * i + 12 * j + 0);
                splats->SHs->set<float>(b, numSHBytes * i + 12 * j + 4);
                splats->SHs->set<float>(c, numSHBytes * i + 12 * j + 8);
            }
        }
        float opacity = buffer.get<float>(srcOffset + header.OFFSETS_OPACITY);
        opacity = 1.0f / (1.0f + std::exp(-opacity));
        splats->color->set<uint16_t>(clamp(65536.0f * opacity, 0.0f, 65535.0f), 8llu * i + 6llu);

        splats->numSplatsLoaded++;
    }

    return splats;
}

// ===========================================================================
// SNSplatsSequence
// ===========================================================================

SNSplatsSequence::SNSplatsSequence(std::string name)
    : SNSplats(name), dmngShadow(name + "_shadow")
{
    // 创建非阻塞上传流 + 事件（disable timing 以降低开销）。
    CUresult r1 = cuStreamCreate(&uploadStream, CU_STREAM_NON_BLOCKING);
    CUresult r2 = cuEventCreate(&uploadEvent, CU_EVENT_DISABLE_TIMING);
    if (r1 != CUDA_SUCCESS || r2 != CUDA_SUCCESS) {
        println("SNSplatsSequence '{}': WARN failed to create async stream/event (r1={}, r2={}), "
                "falling back to blocking behavior", name, (int)r1, (int)r2);
        uploadStream = 0;
        uploadEvent = 0;
    }
}

SNSplatsSequence::~SNSplatsSequence() {
    stopParseThread();
    // 等待上传流排空，避免析构时 HtoD 还在飞。
    if (uploadStream) {
        cuStreamSynchronize(uploadStream);
        cuStreamDestroy(uploadStream);
    }
    if (uploadEvent) cuEventDestroy(uploadEvent);
    println("Destroying SNSplatsSequence node '{}'", name);
}

void SNSplatsSequence::startParseThread() {
    shutdown.store(false);
    parseThread = std::thread([this]{ parseLoop(); });
}

void SNSplatsSequence::stopParseThread() {
    shutdown.store(true);
    nextParseFrame.store(-1);
    cv.notify_all();
    if (parseThread.joinable()) parseThread.join();
}

// ---------------------------------------------------------------------------
// 后台线程主循环：等待 nextParseFrame，解析对应帧到空闲槽，置 ready。
// ---------------------------------------------------------------------------
void SNSplatsSequence::parseLoop() {
    while (!shutdown.load()) {
        int f = nextParseFrame.load();
        if (f < 0 || f >= (int)framePaths.size()) {
            // 无任务，等待。
            std::unique_lock<std::mutex> lk(mtx);
            cv.wait_for(lk, std::chrono::milliseconds(50));
            continue;
        }

        // 找空闲槽。
        ParsedSlot* slot = findFreeSlot();
        if (!slot) {
            // 两槽都占用，等待主线程消费。
            std::unique_lock<std::mutex> lk(mtx);
            cv.wait_for(lk, std::chrono::milliseconds(2));
            continue;
        }

        // 认领这一帧（避免重复解析）。
        int claimed = f;
        nextParseFrame.store(-1);
        parsingFrame.store(claimed);

        // 解析。
        const fs::path& path = framePaths[claimed];
        std::string err;
        shared_ptr<Splats> splats;
        if (!fs::exists(path)) {
            err = std::format("frame file not found: {}", path.string());
        } else {
            splats = loadPlySync(path.string());
            if (!splats || splats->numSplatsLoaded != splats->numSplats || splats->numSplats <= 0) {
                err = std::format("failed to parse frame {}: {}", claimed, path.filename().string());
            }
        }

        // 写入槽。
        slot->splats = splats;
        slot->frameIndex = claimed;
        slot->error = err;
        slot->consumed = false;
        slot->ready = true;
        parsingFrame.store(-1);

        // 通知主线程（虽然主线程是轮询，但 cv 唤醒可加快响应）。
        cv.notify_all();
    }
}

SNSplatsSequence::ParsedSlot* SNSplatsSequence::findFreeSlot() {
    for (auto& s : slots) {
        if (!s.ready || s.consumed) return &s;
    }
    return nullptr;
}

SNSplatsSequence::ParsedSlot* SNSplatsSequence::findReadySlot(int preferredFrame) {
    // 严格匹配：只返回 frameIndex == preferredFrame 的就绪槽。
    // 不能退回「任意就绪帧」——否则暂停/seek 后预取的 targetFrame+1 会被
    // 上传并顶替 currentFrame，静止画面自动多跳一帧。
    for (auto& s : slots) {
        if (s.ready && !s.consumed && s.frameIndex == preferredFrame) {
            return &s;
        }
    }
    return nullptr;
}

// ---------------------------------------------------------------------------
// setFrames: 装入路径，启动后台线程，请求解析首帧。立即返回。
// ---------------------------------------------------------------------------
bool SNSplatsSequence::setFrames(std::vector<fs::path> paths) {
    framePaths = std::move(paths);
    currentFrame = -1;
    targetFrame = 0;
    lastError.clear();
    lastFailedFrame = -1;
    uploadingFrame = -1;
    pendingUploadFrame = -1;

    if (framePaths.empty()) {
        lastError = "empty sequence";
        return false;
    }

    startParseThread();
    nextParseFrame.store(0);
    cv.notify_all();
    return true;
}

// ---------------------------------------------------------------------------
// 主线程每帧调用：驱动异步流水线。
//   1. 若有上传在飞，轮询 event；完成则切换 currentFrame。
//   2. 若无上传在飞，且有就绪的 ParsedSlot，发起异步上传。
//   3. 若无上传在飞且无就绪槽，请求后台解析 targetFrame（预取）。
// ---------------------------------------------------------------------------
void SNSplatsSequence::updateFrame() {
    if (framePaths.empty()) return;

    // 1. 轮询在飞的上传。
    if (uploadingFrame >= 0 && uploadEvent) {
        pollUpload();
    }

    // 2. 无上传在飞时，消费就绪槽。
    if (uploadingFrame < 0) {
        // 先淘汰过期预取：用户 seek 到远处后，槽里残留的旧预取帧永远不会
        // 被 target 命中，占着环形缓冲会饿死解析线程。只保留 target 和
        // target+1（后者是连续播放的预取目标）。
        for (auto& s : slots) {
            if (s.ready && !s.consumed
                && s.frameIndex != targetFrame
                && s.frameIndex != targetFrame + 1) {
                s.consumed = true;
                s.ready = false;
                s.splats.reset();
                cv.notify_all();
            }
        }

        // 只消费 targetFrame 的就绪槽；预取帧留在 CPU 槽等播放推进。
        ParsedSlot* slot = findReadySlot(targetFrame);
        if (slot) {
            if (!slot->error.empty()) {
                // 解析失败：记录错误，标记槽已消费，不发起上传。
                lastError = slot->error;
                lastFailedFrame = slot->frameIndex;
                slot->consumed = true;
                slot->ready = false;
                slot->splats.reset();
            } else {
                beginUpload(slot->splats, slot->frameIndex);
                slot->consumed = true;
                slot->ready = false;
                // 不能在这里释放 CPU 缓冲！cuMemcpyHtoDAsync 还在飞，源内存
                // 必须存活到 event 完成。所有权转移到 inFlightSplats，由
                // pollUpload() 在上传确认完成后释放。提前释放会让后台解析
                // 线程复用该内存，污染在飞拷贝（垃圾 splat 数据）。
                inFlightSplats = std::move(slot->splats);
            }
            cv.notify_all(); // 唤醒后台线程填新槽
        }
    }

    // 3. 预取：若后台线程空闲且无在飞上传，请求解析 targetFrame（或 +1）。
    if (parsingFrame.load() < 0 && nextParseFrame.load() < 0 && uploadingFrame < 0) {
        // 选择要解析的帧：优先 targetFrame（若尚未就绪/未消费），
        // 否则预取 targetFrame+1。
        int want = targetFrame;
        if (want >= 0 && want < (int)framePaths.size()) {
            // 检查是否已有就绪/在飞的 want 帧。
            bool alreadyHave = false;
            for (auto& s : slots) {
                if ((s.ready && !s.consumed && s.frameIndex == want) ||
                    (uploadingFrame == want) || (pendingUploadFrame == want) ||
                    (currentFrame == want)) {
                    alreadyHave = true;
                    break;
                }
            }
            if (!alreadyHave && want != lastFailedFrame) {
                nextParseFrame.store(want);
                cv.notify_all();
            } else if (alreadyHave) {
                // 预取下一帧。
                int next = want + 1;
                if (next < (int)framePaths.size() && next != lastFailedFrame) {
                    bool haveNext = false;
                    for (auto& s : slots) {
                        if ((s.ready && !s.consumed && s.frameIndex == next) ||
                            (uploadingFrame == next) || (pendingUploadFrame == next)) {
                            haveNext = true;
                            break;
                        }
                    }
                    if (!haveNext) {
                        nextParseFrame.store(next);
                        cv.notify_all();
                    }
                }
            }
        }
    }
}

// ---------------------------------------------------------------------------
// 主线程：把 CPU Splats 异步上传到 dmng。
// 先同步 commit（可能重映射虚拟地址），再用 cuMemcpyHtoDAsync 到 uploadStream，
// record uploadEvent。uploadingFrame 标记在飞帧。
// ---------------------------------------------------------------------------
bool SNSplatsSequence::beginUpload(const std::shared_ptr<Splats>& splats, int frameIndex) {
    // 上传到 dmngShadow（不碰 dmng，避免与并发渲染撕裂）。
    // 完成后 pollUpload() 会把 dmng 与 dmngShadow 整体交换，下一帧渲染读新数据。
    auto& gd = dmngShadow.data;
    int64_t N = splats->numSplats;

    gd.numSHCoefficients = splats->numSHCoefficients;
    gd.shDegree = splats->shDegree;

    // commit 是同步的（可能分配物理内存/重映射虚拟地址），必须在主线程做。
    dmngShadow.commit(N);
    gd = dmngShadow.data;
    gd.numSHCoefficients = splats->numSHCoefficients;
    gd.shDegree = splats->shDegree;

    CUstream stream = uploadStream ? uploadStream : CU_STREAM_PER_THREAD;

    CURuntime::check(cuMemcpyHtoDAsync((CUdeviceptr)gd.position,
        splats->position->ptr, sizeof(*gd.position) * N, stream));
    CURuntime::check(cuMemcpyHtoDAsync((CUdeviceptr)gd.scale,
        splats->scale->ptr, sizeof(*gd.scale) * N, stream));
    CURuntime::check(cuMemcpyHtoDAsync((CUdeviceptr)gd.quaternion,
        splats->rotation->ptr, sizeof(*gd.quaternion) * N, stream));
    CURuntime::check(cuMemcpyHtoDAsync((CUdeviceptr)gd.color,
        splats->color->ptr, sizeof(*gd.color) * N, stream));

    if (gd.shDegree > 0 && splats->SHs) {
        int64_t shBytesPerSplat = gd.numSHCoefficients * sizeof(float);
        CURuntime::check(cuMemcpyHtoDAsync((CUdeviceptr)gd.sphericalHarmonics,
            splats->SHs->ptr, shBytesPerSplat * N, stream));
    }

    // 清零 flags（新映射页不保证清零，垃圾 DELETED 位会错误剔除 splat）。
    CURuntime::check(cuMemsetD32Async((CUdeviceptr)gd.flags, 0, N, stream));

    if (uploadEvent) {
        CURuntime::check(cuEventRecord(uploadEvent, stream));
    }

    // 记录 shadow 的帧元数据（交换后这些会出现在 dmng 上）。
    gd.count = N;
    gd.numUploaded = N;

    // AABB 直接写主节点的 aabb（渲染 AABB 与具体哪份缓冲无关）。
    aabb.min = splats->min;
    aabb.max = splats->max;

    uploadingFrame = frameIndex;
    pendingUploadFrame = frameIndex;
    lastError.clear();
    return true;
}

// ---------------------------------------------------------------------------
// 主线程：检查 uploadEvent 是否完成。完成则交换 dmng <-> dmngShadow，
// currentFrame 切换到该帧。交换后 shadow 变成旧帧缓冲（供下一轮上传复用）。
// ---------------------------------------------------------------------------
void SNSplatsSequence::pollUpload() {
    if (uploadingFrame < 0) return;

    bool done;
    if (uploadEvent) {
        done = (cuEventQuery(uploadEvent) == CUDA_SUCCESS);
    } else {
        cuStreamSynchronize(uploadStream ? uploadStream : CU_STREAM_PER_THREAD);
        done = true;
    }

    if (!done) return; // 仍在飞，下一帧再查。

    // 保存当前 dmng 上与「数据缓冲」无关的渲染状态字段——交换后要把它们
    // 恢复到新 dmng（来自 shadow 的默认值会把这些重置，导致 writeDepth /
    // visible / transform 错乱）。min/max/count/numUploaded/SH 配置随帧走，
    // 不复制。
    GaussianData& oldActive = dmng.data;
    bool saveWriteDepth = oldActive.writeDepth;
    bool saveVisible    = oldActive.visible;
    bool saveLocked     = oldActive.locked;
    mat4 saveTransform  = oldActive.transform;

    // 交换 dmng 与 dmngShadow。交换后 dmng 持有刚上传的新帧数据，
    // 渲染管线读取 dmng.data 即得新帧。GaussianDataManager 的成员都是
    // shared_ptr / 值类型，std::swap 安全（不涉及 CUDA context 调用）。
    std::swap(dmng, dmngShadow);

    // 恢复渲染状态字段。
    dmng.data.writeDepth = saveWriteDepth;
    dmng.data.visible    = saveVisible;
    dmng.data.locked     = saveLocked;
    dmng.data.transform  = saveTransform;

    // 序列节点每帧整体换数据：SH 解析（color_resolved）必须每帧全量重算，
    // 不能用内核默认的 10 帧摊销——否则换帧后残留垃圾/过期解析结果，
    // 表现为白色不透明高斯球。
    dmng.data.resolveColorsEveryFrame = true;
    // 异步拷贝已确认完成，在飞的 CPU 源缓冲可以安全释放了。
    inFlightSplats.reset();

    currentFrame = uploadingFrame;
    uploadingFrame = -1;
    pendingUploadFrame = -1;
}

// ---------------------------------------------------------------------------
// discoverFrames
// ---------------------------------------------------------------------------
std::vector<fs::path>
SNSplatsSequence::discoverFrames(const std::string& dirOrPattern, bool naturalSort) {
    std::vector<fs::path> result;

    fs::path p(dirOrPattern);
    fs::path dir;
    std::string pattern;
    bool isGlob = p.filename().string().find('*') != std::string::npos;

    if (isGlob) {
        dir = p.parent_path().empty() ? fs::current_path() : p.parent_path();
        pattern = p.filename().string();
    } else if (fs::is_directory(p)) {
        dir = p;
        pattern = "*.ply";
    } else {
        if (fs::exists(p)) result.push_back(p);
        return result;
    }

    std::error_code ec;
    if (!fs::exists(dir, ec) || !fs::is_directory(dir, ec)) {
        println("SNSplatsSequence::discoverFrames: not a directory: '{}'", dir.string());
        return result;
    }

    std::string reStr;
    for (char c : pattern) {
        switch (c) {
            case '*': reStr += ".*"; break;
            case '?': reStr += '.';  break;
            case '.': reStr += "\\."; break;
            default:
                if (std::ispunct(static_cast<unsigned char>(c)) && c != '_') {
                    reStr += '\\'; reStr += c;
                } else {
                    reStr += c;
                }
        }
    }
    std::regex re(reStr);

    for (auto& entry : fs::directory_iterator(dir, ec)) {
        if (!entry.is_regular_file()) continue;
        std::string fname = entry.path().filename().string();
        if (std::regex_match(fname, re)) {
            result.push_back(entry.path());
        }
    }

    if (naturalSort) {
        std::sort(result.begin(), result.end(), naturalPathLess);
    } else {
        std::sort(result.begin(), result.end());
    }

    return result;
}
