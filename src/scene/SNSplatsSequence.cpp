// SNSplatsSequence implementation.
//
// 主线程同步加载 + 一次性 HtoD 上传的 Lazy 策略。
// 不依赖 LibTorch / 后台线程，与现有渲染管线零特殊分支。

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
// 自然排序比较器：把字符串拆成「非数字段 / 数字段」序列，数字段按数值比较。
// 例: "frame_2" < "frame_10"，但 "frame_2b" > "frame_2a"。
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
            // 数值比较：去掉前导零后按数值；相等则回退到字典序以保持稳定排序。
            unsigned long long va = std::stoull(sa);
            unsigned long long vb = std::stoull(sb);
            if (va != vb) return va < vb;
            if (sa.size() != sb.size()) return sa.size() < sb.size();
            if (sa != sb) return sa < sb;
        } else if (aNum != bNum) {
            // 数字段 < 非数字段（与常见 natural sort 行为一致）
            return aNum;
        } else {
            if (sa != sb) return sa < sb;
        }
    }
    // 较短者居前
    return itA == end && itB != end;
}

static bool naturalPathLess(const fs::path& a, const fs::path& b) {
    return naturalLess(a.filename().string(), b.filename().string());
}

// ---------------------------------------------------------------------------
// 同步 PLY 加载：复用 GSPlyLoader 的解析逻辑，但在当前线程内完成
// （GSPlyLoader::load 把解析 detach 到后台线程，不适合逐帧切换）。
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
        { // COLOR (rgb16 + opacity16, interleaved 8 bytes/splat)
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
    : SNSplats(name)
{
    // 与其它 SNSplats 一致：序列节点默认不写深度（由渲染管线决定）。
    // dmng 在基类构造中已初始化空缓冲；首帧加载时由 replaceDeviceData() 提交。
}

SNSplatsSequence::~SNSplatsSequence() {
    println("Destroying SNSplatsSequence node '{}'", name);
}

bool SNSplatsSequence::setFrames(std::vector<fs::path> paths) {
    framePaths = std::move(paths);
    currentFrame = -1;
    targetFrame = 0;
    lastError.clear();

    if (framePaths.empty()) {
        lastError = "empty sequence";
        return false;
    }
    return loadFrame(0);
}

bool SNSplatsSequence::loadFrame(int frameIndex) {
    if (frameIndex < 0 || frameIndex >= (int)framePaths.size()) {
        lastError = std::format("frame index {} out of range [0,{})", frameIndex, framePaths.size());
        return false;
    }

    const fs::path& path = framePaths[frameIndex];
    if (!fs::exists(path)) {
        lastError = std::format("frame file not found: {}", path.string());
        return false;
    }

    auto splats = loadPlySync(path.string());
    if (!splats || splats->numSplatsLoaded != splats->numSplats || splats->numSplats <= 0) {
        lastError = std::format("failed to parse frame {}: {}", frameIndex, path.filename().string());
        return false;
    }

    replaceDeviceData(splats);
    currentFrame = frameIndex;
    lastError.clear();
    return true;
}

void SNSplatsSequence::replaceDeviceData(const shared_ptr<Splats>& splats) {
    auto& gd = dmng.data;
    int64_t N = splats->numSplats;

    // SH 配置必须在 commit 前写入，因为 commit() 用 numSHCoefficients 计算
    // SH 缓冲的物理内存大小（SplatsManagement.h:93）。帧间 SH 配置变化时
    // commit() 会自然扩容 / 重新映射虚拟地址。
    gd.numSHCoefficients = splats->numSHCoefficients;
    gd.shDegree = splats->shDegree;

    // commit 处理 N 增大（必要时重新映射虚拟地址范围）并刷新各 vm->cptr。
    // 之后必须重新读 dmng.data，因为 commit 可能改了底层虚拟地址。
    dmng.commit(N);
    gd = dmng.data;
    gd.numSHCoefficients = splats->numSHCoefficients;
    gd.shDegree = splats->shDegree;

    CURuntime::check(cuMemcpyHtoD((CUdeviceptr)gd.position,
        splats->position->ptr, sizeof(*gd.position) * N));
    CURuntime::check(cuMemcpyHtoD((CUdeviceptr)gd.scale,
        splats->scale->ptr, sizeof(*gd.scale) * N));
    CURuntime::check(cuMemcpyHtoD((CUdeviceptr)gd.quaternion,
        splats->rotation->ptr, sizeof(*gd.quaternion) * N));
    CURuntime::check(cuMemcpyHtoD((CUdeviceptr)gd.color,
        splats->color->ptr, sizeof(*gd.color) * N));

    if (gd.shDegree > 0 && splats->SHs) {
        int64_t shBytesPerSplat = gd.numSHCoefficients * sizeof(float);
        CURuntime::check(cuMemcpyHtoD((CUdeviceptr)gd.sphericalHarmonics,
            splats->SHs->ptr, shBytesPerSplat * N));
    }

    gd.count = N;
    gd.numUploaded = N;

    // 整帧替换后必须清零 flags：上一帧的选择/删除标志不能带到下一帧，且
    // commit() 新映射的物理页内容不保证清零，垃圾 FLAGS_DELETED 位会让
    // 随机 splat 被渲染剔除。
    CURuntime::check(cuMemsetD32((CUdeviceptr)gd.flags, 0, N));

    // 序列节点的 AABB 取当前帧；transform 不变，所以渲染时世界 AABB
    // 由 Scene::updateTransformations() 自然计算。
    aabb.min = splats->min;
    aabb.max = splats->max;
}

void SNSplatsSequence::updateFrame() {
    if (framePaths.empty()) return;
    if (targetFrame == currentFrame) return;
    // 同一帧加载失败后不要在每个渲染帧上重试（损坏帧的全量解析会卡死主线程，
    // 播放也会停摆）。只在 targetFrame 变化（播放推进或用户再次 seek）时重试。
    if (targetFrame == lastFailedFrame) return;
    // 静默加载新帧。失败时 lastError 已被 loadFrame 设置，UI 会显示。
    if(loadFrame(targetFrame)){
        lastFailedFrame = -1;
    }else{
        lastFailedFrame = targetFrame;
    }
}

// ---------------------------------------------------------------------------
// discoverFrames
// ---------------------------------------------------------------------------
std::vector<fs::path>
SNSplatsSequence::discoverFrames(const std::string& dirOrPattern, bool naturalSort) {
    std::vector<fs::path> result;

    fs::path p(dirOrPattern);
    // 处理 glob 模式：拆出父目录与文件名模式。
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
        // 既非目录也非 glob：当作单文件。
        if (fs::exists(p)) result.push_back(p);
        return result;
    }

    std::error_code ec;
    if (!fs::exists(dir, ec) || !fs::is_directory(dir, ec)) {
        println("SNSplatsSequence::discoverFrames: not a directory: '{}'", dir.string());
        return result;
    }

    // 把 glob '*' 转为 std::regex (".*")，'?' 转为 "."。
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
