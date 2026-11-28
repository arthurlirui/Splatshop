// K4aCapture.cpp
//
// Implementation of the K4A Wrapper RGBD capture layer. This is the only
// translation unit in the project that includes the K4A Wrapper headers
// (k4a/k4a.h, k4arecord/record.h, k4arecord/playback.h); everything
// SDK-specific lives in K4aCapture::Impl. The rest of the codebase only
// sees the SDK-free K4aCapture.h interface.
//
// When SPLATSHOP_HAS_K4A is undefined (wrapper absent) the entire body below
// compiles to nothing. K4aCapture.h is only included by TUs that guard on
// SPLATSHOP_HAS_K4A (SplatEditor.h, gui/k4a*.h), so the class is never
// referenced and no link-time undefined symbols result.

#include "K4aCapture.h"

#include <thread>
#include <mutex>
#include <atomic>
#include <chrono>
#include <cstring>
#include <algorithm>

#include "unsuck.hpp"

// For the DepthEngine OpenGL context workaround (see K4A Wrapper README Q&A #3):
// DepthEngine initializes an internal OpenGL context during
// k4a_device_start_cameras(). If the calling thread already holds a current
// OpenGL context (as the Splatshop main/render thread does), the two contexts
// can conflict and deadlock. We temporarily release the current GL context
// around the start_cameras() call, then restore it.
#ifdef SPLATSHOP_HAS_K4A
#include <GLFW/glfw3.h>
#endif

#ifdef SPLATSHOP_HAS_K4A

#include <k4a/k4a.h>
#ifdef SPLATSHOP_HAS_K4ARECORD
#include <k4arecord/record.h>
#include <k4arecord/playback.h>
#endif

namespace k4a {

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

namespace {

// Copy a k4a_image_t's pixel buffer into a new Buffer and record dimensions.
// Returns nullptr if the image handle is invalid (K4A images can be NULL in
// a capture when the corresponding stream is disabled).
std::shared_ptr<Buffer> copyImage(k4a_image_t img, int& outW, int& outH, int& outStride) {
    outW = outH = outStride = 0;
    if (img == nullptr) return nullptr;

    uint8_t* src = k4a_image_get_buffer(img);
    size_t   size = k4a_image_get_size(img);
    if (src == nullptr || size == 0) return nullptr;

    auto buf = std::make_shared<Buffer>((int64_t)size);
    std::memcpy(buf->data, src, size);
    buf->size = (int64_t)size;

    outW      = k4a_image_get_width_pixels(img);
    outH      = k4a_image_get_height_pixels(img);
    outStride = k4a_image_get_stride_bytes(img);
    return buf;
}

} // namespace

// ---------------------------------------------------------------------------
// PIMPL
// ---------------------------------------------------------------------------
struct K4aCapture::Impl {
    k4a_device_t           device = nullptr;
    k4a_device_configuration_t config;
    K4aStreamConfig        streamCfg;
    bool                   configValid = false;

    // IMU.
    std::atomic<bool>      imuRunning{false};

    // Transformation (lazily created from calibration).
    k4a_transformation_t   transformation = nullptr;
    k4a_calibration_t      calibration{};
    bool                   calibrationReady = false;

    // Recording.
#ifdef SPLATSHOP_HAS_K4ARECORD
    // recordMutex closes the check-to-write window in the capture thread
    // against stopRecording() closing the handle on the main thread;
    // without it the thread can pass its recording/recordHandle checks and
    // then call k4a_record_write_capture() on a freed handle (use-after-free).
    mutable std::mutex     recordMutex;
    k4a_record_t           recordHandle = nullptr;
    std::atomic<bool>      recording{false};
    std::atomic<uint64_t>  recordedFrames{0};
#endif

    // Playback.
#ifdef SPLATSHOP_HAS_K4ARECORD
    k4a_playback_t         playbackHandle = nullptr;
#endif

    // Runtime state.
    std::atomic<bool>      streaming{false};
    std::atomic<bool>      stopRequested{false};
    std::thread            thread;

    mutable std::mutex     frameMutex;
    std::shared_ptr<K4aFrame> latestFrame;

    // FPS measurement.
    std::atomic<float>     measuredFps{0.f};
    int                    frameCounter = 0;
    std::chrono::steady_clock::time_point fpsT0;

    // Frame index counter (monotonic across the streaming session).
    std::atomic<uint64_t>  frameIndex{0};

    // Cached serial number.
    std::string            serialNumber;
};

// ---------------------------------------------------------------------------
// Construction / destruction
// ---------------------------------------------------------------------------

namespace {
// One-time initialization: set the OrbbecSDK extensions directory so the K4A
// wrapper can locate the DepthEngine, filters, and frame processor plugins.
// The extensions/ directory is staged next to the executable by CMake
// (cmake/k4a.cmake POST_BUILD). Without this, DepthEngine initialization
// inside k4a_device_start_cameras() may fail or deadlock.
std::once_flag g_k4aInitFlag;

void initK4aOnce() {
    std::call_once(g_k4aInitFlag, []() {
        // Set the extensions directory to "./extensions" relative to the
        // executable. This matches the CMake POST_BUILD staging path.
        k4a_set_orbbec_extensions_directory("extensions");
        println("K4a: extensions directory set to 'extensions'.");
    });
}
} // namespace

K4aCapture::K4aCapture() : impl(std::make_unique<Impl>()) {
    impl->config = K4A_DEVICE_CONFIG_INIT_DISABLE_ALL;
    initK4aOnce();
}

K4aCapture::~K4aCapture() {
    close();
}

// ---------------------------------------------------------------------------
// Device enumeration
// ---------------------------------------------------------------------------
std::vector<K4aDeviceInfo> K4aCapture::enumerateDevices() {
    std::vector<K4aDeviceInfo> result;
    uint32_t count = k4a_device_get_installed_count();
    for (uint32_t i = 0; i < count; ++i) {
        K4aDeviceInfo info;
        info.index = i;

        k4a_device_t dev = nullptr;
        // Opening the device here can conflict with an already-open device
        // (either via K4A or the OrbbecSDK ob::Pipeline, since the K4A
        // wrapper is built on top of OrbbecSDK and shares the device
        // namespace). If the open fails, report the device as present but
        // inaccessible rather than skipping it, so the combo still shows
        // the correct count.
        if (k4a_device_open(i, &dev) != K4A_RESULT_SUCCEEDED) {
            info.name = "(inaccessible — in use)";
            info.serialNumber = "";
            result.push_back(std::move(info));
            continue;
        }

        // Two-call pattern for serial number.
        size_t snSize = 0;
        k4a_device_get_serialnum(dev, nullptr, &snSize);
        if (snSize > 0) {
            std::vector<char> snBuf(snSize);
            if (k4a_device_get_serialnum(dev, snBuf.data(), &snSize) == K4A_BUFFER_RESULT_SUCCEEDED) {
                info.serialNumber = std::string(snBuf.data());
            }
        }

        k4a_hardware_version_t version{};
        if (k4a_device_get_version(dev, &version) == K4A_RESULT_SUCCEEDED) {
            info.name = "Femto (fw " + std::to_string(version.rgb.major) + "." +
                        std::to_string(version.rgb.minor) + "." +
                        std::to_string(version.rgb.iteration) + ")";
        } else {
            info.name = "K4A Device";
        }

        k4a_device_close(dev);
        result.push_back(std::move(info));
    }
    return result;
}

// ---------------------------------------------------------------------------
// open / close
// ---------------------------------------------------------------------------
bool K4aCapture::open(uint32_t index) {
    if (impl->device) {
        println("K4a: device already open.");
        return true;
    }

    uint32_t count = k4a_device_get_installed_count();
    if (index >= count) {
        println("K4a: device index {} out of range ({} connected).", index, count);
        return false;
    }

    if (k4a_device_open(index, &impl->device) != K4A_RESULT_SUCCEEDED) {
        println("K4a: failed to open device {}.", index);
        impl->device = nullptr;
        return false;
    }

    // Cache serial number.
    size_t snSize = 0;
    k4a_device_get_serialnum(impl->device, nullptr, &snSize);
    if (snSize > 0) {
        std::vector<char> snBuf(snSize);
        if (k4a_device_get_serialnum(impl->device, snBuf.data(), &snSize) == K4A_BUFFER_RESULT_SUCCEEDED) {
            impl->serialNumber = std::string(snBuf.data());
        }
    }

    println("K4a: opened device {} (serial: {}).", index, impl->serialNumber);
    return true;
}

void K4aCapture::close() {
    stop();
#ifdef SPLATSHOP_HAS_K4ARECORD
    stopRecording();
    closePlayback();
#endif
    if (impl->transformation) {
        k4a_transformation_destroy(impl->transformation);
        impl->transformation = nullptr;
    }
    if (impl->device) {
        k4a_device_close(impl->device);
        impl->device = nullptr;
        impl->serialNumber.clear();
        impl->calibrationReady = false;
    }
}

bool K4aCapture::isOpen() const {
    return impl->device != nullptr;
}

// ---------------------------------------------------------------------------
// start / stop
// ---------------------------------------------------------------------------
bool K4aCapture::start(const K4aStreamConfig& cfg) {
    if (!impl->device) {
        println("K4a: start() called but no device is open.");
        return false;
    }
    if (impl->streaming) {
        println("K4a: already streaming.");
        return true;
    }

    impl->streamCfg = cfg;
    impl->configValid = true;

    // Build the K4A device configuration from K4aStreamConfig.
    k4a_device_configuration_t& kc = impl->config;
    kc = K4A_DEVICE_CONFIG_INIT_DISABLE_ALL;
    kc.color_format              = cfg.colorFormat;
    kc.color_resolution          = cfg.colorRes;
    kc.depth_mode                = cfg.depthMode;
    kc.camera_fps                = cfg.fps;
    kc.synchronized_images_only  = cfg.synchronizedImagesOnly;
    kc.depth_delay_off_color_usec = cfg.depthDelayOffColorUsec;
    kc.disable_streaming_indicator = cfg.disableStreamingIndicator;

    switch (cfg.syncMode) {
        case K4A_SYNC_MASTER:      kc.wired_sync_mode = K4A_WIRED_SYNC_MODE_MASTER; break;
        case K4A_SYNC_SUBORDINATE: kc.wired_sync_mode = K4A_WIRED_SYNC_MODE_SUBORDINATE; break;
        default:                   kc.wired_sync_mode = K4A_WIRED_SYNC_MODE_STANDALONE; break;
    }
    kc.subordinate_delay_off_master_usec = cfg.subordinateDelayOffMasterUsec;

    // DepthEngine OpenGL context workaround (K4A Wrapper README Q&A #3):
    // k4a_device_start_cameras() initializes DepthEngine, which creates an
    // internal OpenGL context. If the calling thread holds a current GL
    // context, the two contexts conflict and deadlock. Temporarily release
    // the current GL context, start the cameras, then restore it.
    GLFWwindow* savedCtx = glfwGetCurrentContext();
    if (savedCtx) glfwMakeContextCurrent(nullptr);

    k4a_result_t startResult = k4a_device_start_cameras(impl->device, &kc);

    if (savedCtx) glfwMakeContextCurrent(savedCtx);

    if (startResult != K4A_RESULT_SUCCEEDED) {
        println("K4a: k4a_device_start_cameras failed.");
        return false;
    }

    // Fetch calibration for the current depth mode / color resolution.
    if (k4a_device_get_calibration(impl->device, kc.depth_mode, kc.color_resolution, &impl->calibration) == K4A_RESULT_SUCCEEDED) {
        impl->calibrationReady = true;
        // Recreate the transformation handle if it exists (config may have changed).
        if (impl->transformation) {
            k4a_transformation_destroy(impl->transformation);
        }
        impl->transformation = k4a_transformation_create(&impl->calibration);
    } else {
        impl->calibrationReady = false;
        println("K4a: failed to get device calibration.");
    }

    impl->stopRequested.store(false);
    impl->frameCounter = 0;
    impl->frameIndex.store(0);
    impl->fpsT0 = std::chrono::steady_clock::now();
    impl->streaming.store(true);
    impl->thread = std::thread(&K4aCapture::captureLoop, this);

    println("K4a: streaming started.");
    return true;
}

void K4aCapture::stop() {
#ifdef SPLATSHOP_HAS_K4ARECORD
    // Stop recording before stopping cameras so the final flush succeeds.
    if (impl->recording.load()) {
        stopRecording();
    }
#endif

    if (!impl->streaming.load()) return;

    // Signal the capture thread to exit. The thread checks this flag at the
    // top of each loop iteration. Setting streaming=false first prevents
    // any new getLatestFrame() callers from racing with the teardown.
    impl->stopRequested.store(true);
    impl->streaming.store(false);

    // Stop IMU first (it may be using the device internally).
    if (impl->imuRunning.load()) {
        k4a_device_stop_imu(impl->device);
        impl->imuRunning.store(false);
    }

    // Stop cameras — this causes any blocking k4a_device_get_capture() call
    // in the capture thread to return K4A_WAIT_RESULT_FAILED, unblocking it.
    // We call stop_cameras BEFORE joining the thread because get_capture()
    // would otherwise block forever on the joined device.
    k4a_device_stop_cameras(impl->device);

    // Now join the capture thread (it should exit promptly after stop_cameras).
    if (impl->thread.joinable()) {
        impl->thread.join();
    }

    std::lock_guard<std::mutex> lk(impl->frameMutex);
    impl->latestFrame.reset();

    println("K4a: streaming stopped.");
}

bool K4aCapture::isStreaming() const {
    return impl->streaming.load();
}

void K4aCapture::getStreamConfig(K4aStreamConfig& cfg) const {
    cfg = impl->streamCfg;
}

// ---------------------------------------------------------------------------
// IMU
// ---------------------------------------------------------------------------
bool K4aCapture::startImu() {
    if (!impl->device || !impl->streaming.load()) {
        println("K4a: cannot start IMU — device not open or not streaming.");
        return false;
    }
    if (impl->imuRunning.load()) return true;
    if (k4a_device_start_imu(impl->device) != K4A_RESULT_SUCCEEDED) {
        println("K4a: k4a_device_start_imu failed.");
        return false;
    }
    impl->imuRunning.store(true);
    return true;
}

void K4aCapture::stopImu() {
    if (!impl->imuRunning.load()) return;
    k4a_device_stop_imu(impl->device);
    impl->imuRunning.store(false);
}

bool K4aCapture::getImuSample(K4aImuSample& out) {
    if (!impl->imuRunning.load()) return false;
    k4a_imu_sample_t sample{};
    if (k4a_device_get_imu_sample(impl->device, &sample, 0) != K4A_WAIT_RESULT_SUCCEEDED) {
        return false;
    }
    out.temperature = sample.temperature;
    out.accX  = sample.acc_sample.xyz.x;
    out.accY  = sample.acc_sample.xyz.y;
    out.accZ  = sample.acc_sample.xyz.z;
    out.gyroX = sample.gyro_sample.xyz.x;
    out.gyroY = sample.gyro_sample.xyz.y;
    out.gyroZ = sample.gyro_sample.xyz.z;
    out.accTimeUs  = sample.acc_timestamp_usec;
    out.gyroTimeUs = sample.gyro_timestamp_usec;
    return true;
}

// ---------------------------------------------------------------------------
// Frame retrieval
// ---------------------------------------------------------------------------
std::shared_ptr<K4aFrame> K4aCapture::getLatestFrame() {
    std::lock_guard<std::mutex> lk(impl->frameMutex);
    return impl->latestFrame;
}

// ---------------------------------------------------------------------------
// Device info
// ---------------------------------------------------------------------------
std::string K4aCapture::getSerialNumber() const {
    return impl->serialNumber;
}

// ---------------------------------------------------------------------------
// Calibration
// ---------------------------------------------------------------------------
bool K4aCapture::getCalibration(k4a_calibration_t& out) const {
    if (!impl->calibrationReady) return false;
    out = impl->calibration;
    return true;
}

std::string K4aCapture::getRawCalibration() const {
    if (!impl->device) return "";

    size_t rawSize = 0;
    k4a_device_get_raw_calibration(impl->device, nullptr, &rawSize);
    if (rawSize == 0) return "";

    std::vector<uint8_t> rawBuf(rawSize);
    if (k4a_device_get_raw_calibration(impl->device, rawBuf.data(), &rawSize) != K4A_BUFFER_RESULT_SUCCEEDED) {
        return "";
    }
    return std::string(reinterpret_cast<char*>(rawBuf.data()), rawSize);
}

// ---------------------------------------------------------------------------
// Coordinate transformation
// ---------------------------------------------------------------------------

std::shared_ptr<Buffer> K4aCapture::transformDepthToColor(int& outW, int& outH) {
    outW = outH = 0;
    if (!impl->transformation || !impl->calibrationReady) {
        println("K4a: transformDepthToColor — no transformation handle.");
        return nullptr;
    }

    auto frame = getLatestFrame();
    if (!frame || !frame->depthData) {
        println("K4a: transformDepthToColor — no depth frame available.");
        return nullptr;
    }

    int colorW = impl->calibration.color_camera_calibration.resolution_width;
    int colorH = impl->calibration.color_camera_calibration.resolution_height;

    k4a_image_t transformed = nullptr;
    if (k4a_image_create(K4A_IMAGE_FORMAT_DEPTH16, colorW, colorH, colorW * (int)sizeof(uint16_t), &transformed) != K4A_RESULT_SUCCEEDED) {
        println("K4a: transformDepthToColor — k4a_image_create failed.");
        return nullptr;
    }

    // Create a k4a_image_t wrapping the depth buffer. We use
    // k4a_image_create_from_buffer so we don't need to copy.
    k4a_image_t depthImg = nullptr;
    if (k4a_image_create_from_buffer(K4A_IMAGE_FORMAT_DEPTH16, frame->depthWidth, frame->depthHeight,
                                     frame->depthWidth * (int)sizeof(uint16_t),
                                     (uint8_t*)frame->depthData->data, frame->depthData->size,
                                     nullptr, nullptr, &depthImg) != K4A_RESULT_SUCCEEDED) {
        k4a_image_release(transformed);
        println("K4a: transformDepthToColor — k4a_image_create_from_buffer failed.");
        return nullptr;
    }

    k4a_result_t res = k4a_transformation_depth_image_to_color_camera(
        impl->transformation, depthImg, transformed);

    std::shared_ptr<Buffer> result;
    if (res == K4A_RESULT_SUCCEEDED) {
        size_t sz = k4a_image_get_size(transformed);
        result = std::make_shared<Buffer>((int64_t)sz);
        std::memcpy(result->data, k4a_image_get_buffer(transformed), sz);
        result->size = (int64_t)sz;
        outW = colorW;
        outH = colorH;
    } else {
        println("K4a: k4a_transformation_depth_image_to_color_camera failed.");
    }

    k4a_image_release(depthImg);
    k4a_image_release(transformed);
    return result;
}

std::shared_ptr<Buffer> K4aCapture::transformColorToDepth(int& outW, int& outH) {
    outW = outH = 0;
    if (!impl->transformation || !impl->calibrationReady) {
        println("K4a: transformColorToDepth — no transformation handle.");
        return nullptr;
    }

    auto frame = getLatestFrame();
    if (!frame || !frame->depthData || !frame->colorData) {
        println("K4a: transformColorToDepth — no depth/color frame available.");
        return nullptr;
    }

    int depthW = impl->calibration.depth_camera_calibration.resolution_width;
    int depthH = impl->calibration.depth_camera_calibration.resolution_height;

    k4a_image_t transformed = nullptr;
    // Color-to-depth output format must match the color image's format.
    // Compute the output stride based on the format's bytes-per-pixel.
    k4a_image_format_t fmt = frame->colorFormat;
    if (fmt == K4A_IMAGE_FORMAT_COLOR_MJPG) {
        // MJPG cannot be a transform output; skip.
        println("K4a: transformColorToDepth — MJPG color format not supported for transform output. Use BGRA32.");
        return nullptr;
    }
    int bpp = 4; // BGRA32 default
    if (fmt == K4A_IMAGE_FORMAT_COLOR_YUY2) bpp = 2;
    else if (fmt == K4A_IMAGE_FORMAT_COLOR_NV12) bpp = 1; // NV12 Y plane only
    int stride = depthW * bpp;
    if (k4a_image_create(fmt, depthW, depthH, stride, &transformed) != K4A_RESULT_SUCCEEDED) {
        println("K4a: transformColorToDepth — k4a_image_create failed.");
        return nullptr;
    }

    k4a_image_t depthImg = nullptr;
    k4a_image_create_from_buffer(K4A_IMAGE_FORMAT_DEPTH16, frame->depthWidth, frame->depthHeight,
                                 frame->depthWidth * (int)sizeof(uint16_t),
                                 (uint8_t*)frame->depthData->data, frame->depthData->size,
                                 nullptr, nullptr, &depthImg);

    k4a_image_t colorImg = nullptr;
    k4a_image_create_from_buffer(fmt, frame->colorWidth, frame->colorHeight,
                                 frame->colorStrideBytes,
                                 (uint8_t*)frame->colorData->data, frame->colorData->size,
                                 nullptr, nullptr, &colorImg);

    k4a_result_t res = k4a_transformation_color_image_to_depth_camera(
        impl->transformation, depthImg, colorImg, transformed);

    std::shared_ptr<Buffer> result;
    if (res == K4A_RESULT_SUCCEEDED) {
        size_t sz = k4a_image_get_size(transformed);
        result = std::make_shared<Buffer>((int64_t)sz);
        std::memcpy(result->data, k4a_image_get_buffer(transformed), sz);
        result->size = (int64_t)sz;
        outW = depthW;
        outH = depthH;
    } else {
        println("K4a: k4a_transformation_color_image_to_depth_camera failed.");
    }

    if (depthImg) k4a_image_release(depthImg);
    if (colorImg) k4a_image_release(colorImg);
    k4a_image_release(transformed);
    return result;
}

std::shared_ptr<Buffer> K4aCapture::depthToPointCloud(int& outW, int& outH) {
    outW = outH = 0;
    if (!impl->transformation || !impl->calibrationReady) {
        println("K4a: depthToPointCloud — no transformation handle.");
        return nullptr;
    }

    auto frame = getLatestFrame();
    if (!frame || !frame->depthData) {
        println("K4a: depthToPointCloud — no depth frame available.");
        return nullptr;
    }

    int depthW = frame->depthWidth;
    int depthH = frame->depthHeight;

    k4a_image_t xyzImg = nullptr;
    if (k4a_image_create(K4A_IMAGE_FORMAT_CUSTOM, depthW, depthH,
                         depthW * 3 * (int)sizeof(int16_t), &xyzImg) != K4A_RESULT_SUCCEEDED) {
        println("K4a: depthToPointCloud — k4a_image_create failed.");
        return nullptr;
    }

    k4a_image_t depthImg = nullptr;
    k4a_image_create_from_buffer(K4A_IMAGE_FORMAT_DEPTH16, depthW, depthH,
                                 depthW * (int)sizeof(uint16_t),
                                 (uint8_t*)frame->depthData->data, frame->depthData->size,
                                 nullptr, nullptr, &depthImg);

    k4a_result_t res = k4a_transformation_depth_image_to_point_cloud(
        impl->transformation, depthImg, K4A_CALIBRATION_TYPE_DEPTH, xyzImg);

    std::shared_ptr<Buffer> result;
    if (res == K4A_RESULT_SUCCEEDED) {
        size_t sz = k4a_image_get_size(xyzImg);
        result = std::make_shared<Buffer>((int64_t)sz);
        std::memcpy(result->data, k4a_image_get_buffer(xyzImg), sz);
        result->size = (int64_t)sz;
        outW = depthW;
        outH = depthH;
    } else {
        println("K4a: k4a_transformation_depth_image_to_point_cloud failed.");
    }

    if (depthImg) k4a_image_release(depthImg);
    k4a_image_release(xyzImg);
    return result;
}

std::shared_ptr<Buffer> K4aCapture::colorizedPointCloud(int& outW, int& outH) {
    outW = outH = 0;
    if (!impl->transformation || !impl->calibrationReady) {
        println("K4a: colorizedPointCloud — no transformation handle.");
        return nullptr;
    }

    auto frame = getLatestFrame();
    if (!frame || !frame->depthData || !frame->colorData) {
        println("K4a: colorizedPointCloud — no depth/color frame available.");
        return nullptr;
    }

    // Step 1: transform depth into color camera resolution.
    int colorW = impl->calibration.color_camera_calibration.resolution_width;
    int colorH = impl->calibration.color_camera_calibration.resolution_height;

    k4a_image_t depthInColor = nullptr;
    if (k4a_image_create(K4A_IMAGE_FORMAT_DEPTH16, colorW, colorH,
                         colorW * (int)sizeof(uint16_t), &depthInColor) != K4A_RESULT_SUCCEEDED) {
        println("K4a: colorizedPointCloud — k4a_image_create (depth) failed.");
        return nullptr;
    }

    k4a_image_t depthImg = nullptr;
    k4a_image_create_from_buffer(K4A_IMAGE_FORMAT_DEPTH16, frame->depthWidth, frame->depthHeight,
                                 frame->depthWidth * (int)sizeof(uint16_t),
                                 (uint8_t*)frame->depthData->data, frame->depthData->size,
                                 nullptr, nullptr, &depthImg);

    if (k4a_transformation_depth_image_to_color_camera(impl->transformation, depthImg, depthInColor) != K4A_RESULT_SUCCEEDED) {
        println("K4a: colorizedPointCloud — depth_image_to_color_camera failed.");
        k4a_image_release(depthImg);
        k4a_image_release(depthInColor);
        return nullptr;
    }

    // Step 2: generate XYZ point cloud from the aligned depth (in color space).
    k4a_image_t xyzImg = nullptr;
    if (k4a_image_create(K4A_IMAGE_FORMAT_CUSTOM, colorW, colorH,
                         colorW * 3 * (int)sizeof(int16_t), &xyzImg) != K4A_RESULT_SUCCEEDED) {
        k4a_image_release(depthImg);
        k4a_image_release(depthInColor);
        println("K4a: colorizedPointCloud — k4a_image_create (xyz) failed.");
        return nullptr;
    }

    if (k4a_transformation_depth_image_to_point_cloud(impl->transformation, depthInColor,
                                                       K4A_CALIBRATION_TYPE_COLOR, xyzImg) != K4A_RESULT_SUCCEEDED) {
        println("K4a: colorizedPointCloud — depth_image_to_point_cloud failed.");
        k4a_image_release(depthImg);
        k4a_image_release(depthInColor);
        k4a_image_release(xyzImg);
        return nullptr;
    }

    // Step 3: combine XYZ (int16 mm) + color (BGRA32) into a packed
    // {float x,y,z; uint8_t r,g,b} point buffer.
    int16_t* xyz = reinterpret_cast<int16_t*>(k4a_image_get_buffer(xyzImg));
    uint8_t* color = reinterpret_cast<uint8_t*>(frame->colorData->data);

    // Determine color pixel size (MJPG would need decoding — caller should
    // use BGRA32 for colorized point clouds).
    int colorBpp = 4;
    if (frame->colorFormat == K4A_IMAGE_FORMAT_COLOR_MJPG) {
        println("K4a: colorizedPointCloud — MJPG color not supported. Use BGRA32 color format.");
        k4a_image_release(depthImg);
        k4a_image_release(depthInColor);
        k4a_image_release(xyzImg);
        return nullptr;
    }
    // BGRA32 = 4, YUY2 = 2, NV12 varies. We only support BGRA32 / RGBA here.
    if (frame->colorFormat != K4A_IMAGE_FORMAT_COLOR_BGRA32) {
        println("K4a: colorizedPointCloud — color format {} not supported, use BGRA32.", (int)frame->colorFormat);
        k4a_image_release(depthImg);
        k4a_image_release(depthInColor);
        k4a_image_release(xyzImg);
        return nullptr;
    }

    constexpr int pointStride = sizeof(float) * 3 + 3; // x,y,z + r,g,b = 15 bytes
    int64_t pointCount = (int64_t)colorW * colorH;
    auto result = std::make_shared<Buffer>(pointStride * pointCount);
    auto* dst = reinterpret_cast<uint8_t*>(result->data);
    result->size = pointStride * pointCount;

    for (int64_t i = 0; i < pointCount; ++i) {
        float x = xyz[i * 3 + 0] * 0.001f; // mm → m
        float y = xyz[i * 3 + 1] * 0.001f;
        float z = xyz[i * 3 + 2] * 0.001f;
        std::memcpy(dst + pointStride * i + 0,  &x, sizeof(float));
        std::memcpy(dst + pointStride * i + 4,  &y, sizeof(float));
        std::memcpy(dst + pointStride * i + 8,  &z, sizeof(float));
        // BGRA → RGB
        dst[pointStride * i + 12] = color[i * colorBpp + 2]; // R
        dst[pointStride * i + 13] = color[i * colorBpp + 1]; // G
        dst[pointStride * i + 14] = color[i * colorBpp + 0]; // B
    }

    outW = colorW;
    outH = colorH;

    k4a_image_release(depthImg);
    k4a_image_release(depthInColor);
    k4a_image_release(xyzImg);
    return result;
}

// ---------------------------------------------------------------------------
// MKV recording
// ---------------------------------------------------------------------------
#ifdef SPLATSHOP_HAS_K4ARECORD
bool K4aCapture::startRecording(const K4aRecordConfig& cfg) {
    if (impl->recording.load()) {
        println("K4a: already recording.");
        return true;
    }
    if (!impl->device) {
        println("K4a: cannot record — no device open.");
        return false;
    }

    // Use the active device configuration for the recording.
    k4a_record_t rec = nullptr;
    if (k4a_record_create(cfg.filePath.c_str(), impl->device, impl->config, &rec) != K4A_RESULT_SUCCEEDED) {
        println("K4a: k4a_record_create failed for '{}'.", cfg.filePath);
        return false;
    }

    if (cfg.recordImu) {
        k4a_record_add_imu_track(rec);
    }

    if (k4a_record_write_header(rec) != K4A_RESULT_SUCCEEDED) {
        println("K4a: k4a_record_write_header failed.");
        k4a_record_close(rec);
        return false;
    }

    impl->recordHandle = rec;
    impl->recordedFrames.store(0);
    impl->recording.store(true);
    println("K4a: recording started to '{}'.", cfg.filePath);
    return true;
}

void K4aCapture::stopRecording() {
#ifdef SPLATSHOP_HAS_K4ARECORD
    if (!impl->recording.load()) return;
    {
        // Take recordMutex so an in-flight k4a_record_write_capture() on the
        // capture thread finishes before we close the handle.
        std::lock_guard<std::mutex> recLk(impl->recordMutex);
        impl->recording.store(false);
        if (impl->recordHandle) {
            k4a_record_close(impl->recordHandle);
            impl->recordHandle = nullptr;
        }
    }
    println("K4a: recording stopped ({} frames).", impl->recordedFrames.load());
#endif
}

bool K4aCapture::isRecording() const {
    return impl->recording.load();
}

uint64_t K4aCapture::getRecordedFrameCount() const {
    return impl->recordedFrames.load();
}

// ---------------------------------------------------------------------------
// MKV playback
// ---------------------------------------------------------------------------
bool K4aCapture::openPlayback(const std::string& path) {
    if (impl->playbackHandle) {
        println("K4a: playback already open.");
        return true;
    }

    k4a_playback_t pb = nullptr;
    if (k4a_playback_open(path.c_str(), &pb) != K4A_RESULT_SUCCEEDED) {
        println("K4a: k4a_playback_open failed for '{}'.", path);
        return false;
    }

    impl->playbackHandle = pb;
    println("K4a: playback opened '{}'.", path);
    return true;
}

void K4aCapture::closePlayback() {
    if (!impl->playbackHandle) return;
    k4a_playback_close(impl->playbackHandle);
    impl->playbackHandle = nullptr;
}

bool K4aCapture::isOpenPlayback() const {
    return impl->playbackHandle != nullptr;
}

bool K4aCapture::playbackGetNextCapture(std::shared_ptr<K4aFrame>& out) {
    if (!impl->playbackHandle) return false;

    k4a_capture_t capture = nullptr;
    k4a_stream_result_t res = k4a_playback_get_next_capture(impl->playbackHandle, &capture);
    if (res != K4A_STREAM_RESULT_SUCCEEDED) {
        if (res == K4A_STREAM_RESULT_EOF) {
            // End of recording — not an error.
        } else {
            println("K4a: playback_get_next_capture failed.");
        }
        return false;
    }

    auto frame = std::make_shared<K4aFrame>();

    k4a_image_t colorImg = k4a_capture_get_color_image(capture);
    k4a_image_t depthImg = k4a_capture_get_depth_image(capture);
    k4a_image_t irImg    = k4a_capture_get_ir_image(capture);

    if (colorImg) {
        int stride = 0;
        frame->colorData = copyImage(colorImg, frame->colorWidth, frame->colorHeight, stride);
        frame->colorStrideBytes = stride;
        frame->colorFormat = k4a_image_get_format(colorImg);
        k4a_image_release(colorImg);
    }
    if (depthImg) {
        int dummy;
        frame->depthData = copyImage(depthImg, frame->depthWidth, frame->depthHeight, dummy);
        k4a_image_release(depthImg);
    }
    if (irImg) {
        int dummy;
        frame->irData = copyImage(irImg, frame->irWidth, frame->irHeight, dummy);
        k4a_image_release(irImg);
    }

    k4a_capture_release(capture);
    out = frame;
    return true;
}

bool K4aCapture::playbackSeek(int64_t timeUs) {
    if (!impl->playbackHandle) return false;
    return k4a_playback_seek_timestamp(impl->playbackHandle, timeUs, K4A_PLAYBACK_SEEK_BEGIN) == K4A_RESULT_SUCCEEDED;
}

int64_t K4aCapture::playbackGetLength() const {
    if (!impl->playbackHandle) return 0;
    return k4a_playback_get_recording_length_usec(impl->playbackHandle);
}
#endif // SPLATSHOP_HAS_K4ARECORD

// ---------------------------------------------------------------------------
// FPS
// ---------------------------------------------------------------------------
float K4aCapture::getMeasuredFps() const {
    return impl->measuredFps.load();
}

// ---------------------------------------------------------------------------
// Capture loop (background thread)
// ---------------------------------------------------------------------------
void K4aCapture::captureLoop() {
    auto& impl = *this->impl;

    while (!impl.stopRequested.load()) {
        k4a_capture_t capture = nullptr;
        k4a_wait_result_t res = k4a_device_get_capture(impl.device, &capture, 1000);
        if (res == K4A_WAIT_RESULT_TIMEOUT) {
            continue;
        }
        if (res != K4A_WAIT_RESULT_SUCCEEDED) {
            println("K4a: captureLoop — k4a_device_get_capture failed.");
            break;
        }

        // If recording, write the raw capture to the MKV file before
        // decomposing it (the recording API needs the full capture handle).
#ifdef SPLATSHOP_HAS_K4ARECORD
        {
            // Hold recordMutex across check + write so stopRecording() cannot
            // close the handle between the two (use-after-free).
            std::lock_guard<std::mutex> recLk(impl.recordMutex);
            if (impl.recording.load() && impl.recordHandle) {
                if (k4a_record_write_capture(impl.recordHandle, capture) == K4A_RESULT_SUCCEEDED) {
                    impl.recordedFrames.fetch_add(1);
                } else {
                    println("K4a: k4a_record_write_capture failed.");
                }
            }
        }
#endif

        // Decompose the capture into color / depth / IR images.
        auto frame = std::make_shared<K4aFrame>();

        k4a_image_t colorImg = k4a_capture_get_color_image(capture);
        k4a_image_t depthImg = k4a_capture_get_depth_image(capture);
        k4a_image_t irImg    = k4a_capture_get_ir_image(capture);

        // Extract the timestamp BEFORE releasing the image handles.
        // Reading timestamp after k4a_image_release() is a use-after-free.
        frame->timestampUs = 0;
        if (colorImg) {
            frame->timestampUs = k4a_image_get_device_timestamp_usec(colorImg);
        } else if (depthImg) {
            frame->timestampUs = k4a_image_get_device_timestamp_usec(depthImg);
        }

        if (colorImg) {
            int stride = 0;
            frame->colorData = copyImage(colorImg, frame->colorWidth, frame->colorHeight, stride);
            frame->colorStrideBytes = stride;
            frame->colorFormat = k4a_image_get_format(colorImg);
            k4a_image_release(colorImg);
        }
        if (depthImg) {
            int dummy;
            frame->depthData = copyImage(depthImg, frame->depthWidth, frame->depthHeight, dummy);
            k4a_image_release(depthImg);
        }
        if (irImg) {
            int dummy;
            frame->irData = copyImage(irImg, frame->irWidth, frame->irHeight, dummy);
            k4a_image_release(irImg);
        }

        frame->frameIndex = impl.frameIndex.fetch_add(1);

        {
            std::lock_guard<std::mutex> lk(impl.frameMutex);
            impl.latestFrame = frame;
        }

        // FPS measurement.
        impl.frameCounter++;
        auto now = std::chrono::steady_clock::now();
        auto elapsed = std::chrono::duration<double>(now - impl.fpsT0).count();
        if (elapsed >= 1.0) {
            impl.measuredFps.store((float)(impl.frameCounter / elapsed));
            impl.frameCounter = 0;
            impl.fpsT0 = now;
        }

        k4a_capture_release(capture);
    }
}

} // namespace k4a

#endif // SPLATSHOP_HAS_K4A
