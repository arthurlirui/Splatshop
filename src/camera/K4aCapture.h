#pragma once

// K4aCapture.h
//
// K4A Wrapper RGBD camera capture layer.
//
// K4aCapture owns a k4a_device_t (opened via k4a_device_open) and runs a
// background thread that polls synchronized captures via
// k4a_device_get_capture(). Captures are decomposed into color/depth/IR
// images, copied into host-side K4aFrame buffers, and published as the
// "latest frame" under a mutex. The capture thread never touches CUDA / GL /
// the scene graph — consumers pull frames from the main thread and do GPU
// upload themselves.
//
// The module also wraps:
//   - Coordinate transformation (k4a_transformation_*): depth↔color alignment
//     and depth→point-cloud generation.
//   - MKV recording (k4arecord): captures are written to a .mkv file in the
//     polling thread (gated by SPLATSHOP_HAS_K4ARECORD).
//   - MKV playback (k4arecord): opens a .mkv file and reads captures
//     sequentially (gated by SPLATSHOP_HAS_K4ARECORD).
//
// The K4A C headers are intentionally NOT included here: `k4a_*_t` types are
// forward-declared and the real handles live behind a PIMPL (`Impl`) defined
// only in K4aCapture.cpp. This keeps the wrapper a build-time-only dependency
// of the .cpp translation unit.
//
// All SDK errors are caught and reported via println; methods return
// false / nullptr on failure rather than throwing.

#include <memory>
#include <string>
#include <vector>

#include "K4aTypes.h"

// Forward declarations of the K4A opaque handle types. These are defined as
// `typedef struct _k4a_device_t *_k4a_device_t;` etc. in k4atypes.h via the
// K4A_DECLARE_HANDLE macro. We replicate the pointer-to-opaque-struct pattern
// here so the header compiles without the SDK.
typedef struct _k4a_device_t      *k4a_device_t;
typedef struct _k4a_capture_t     *k4a_capture_t;
typedef struct _k4a_image_t       *k4a_image_t;
typedef struct _k4a_transformation_t *k4a_transformation_t;
#ifdef SPLATSHOP_HAS_K4ARECORD
// These are already declared by the k4arecord headers; we don't redeclare.
#endif

namespace k4a {

class K4aCapture {
public:
    // ------------------------------------------------------------------
    // Device enumeration. May be called without an instance. Returns one
    // K4aDeviceInfo per connected device (index = position in the list).
    // ------------------------------------------------------------------
    static std::vector<K4aDeviceInfo> enumerateDevices();

    K4aCapture();
    ~K4aCapture();

    K4aCapture(const K4aCapture&) = delete;
    K4aCapture& operator=(const K4aCapture&) = delete;

    // ------------------------------------------------------------------
    // Lifecycle.
    //
    // open()   — select a device by index (0-based). Returns false if no
    //             device is available or the index is out of range.
    // close()  — stop() + release the device handle.
    // ------------------------------------------------------------------
    bool open(uint32_t index = 0);
    void close();
    bool isOpen() const;

    // ------------------------------------------------------------------
    // Streaming.
    //
    // start() — apply the current K4aStreamConfig and start the cameras +
    //            polling thread. Returns false on failure.
    // stop()  — stop the cameras and join the polling thread.
    // ------------------------------------------------------------------
    bool start(const K4aStreamConfig& cfg);
    void stop();
    bool isStreaming() const;

    // Read back the config used at the last start().
    void getStreamConfig(K4aStreamConfig& cfg) const;

    // ------------------------------------------------------------------
    // IMU.
    //
    // startImu() / stopImu() enable/disable the IMU (can be called after
    // start()). getImuSample() polls the latest IMU sample (non-blocking,
    // timeout 0). Returns false if IMU not started or no sample available.
    // ------------------------------------------------------------------
    bool startImu();
    void stopImu();
    bool getImuSample(K4aImuSample& out);

    // ------------------------------------------------------------------
    // Frame retrieval (polling). Returns the most recent synchronized
    // frame, or nullptr if none has arrived yet. The returned frame is a
    // snapshot; it is safe to hold across frames.
    // ------------------------------------------------------------------
    std::shared_ptr<K4aFrame> getLatestFrame();

    // ------------------------------------------------------------------
    // Device info.
    // ------------------------------------------------------------------
    std::string getSerialNumber() const;

    // ------------------------------------------------------------------
    // Calibration.
    //
    // getCalibration() fills a k4a_calibration_t for the current depth mode
    // / color resolution. Returns false if not open or not streaming.
    // getRawCalibration() returns the raw calibration blob as a string.
    // ------------------------------------------------------------------
    bool getCalibration(k4a_calibration_t& out) const;
    std::string getRawCalibration() const;

    // ------------------------------------------------------------------
    // Coordinate transformation (depth ↔ color, depth → point cloud).
    //
    // The transformation handle is lazily created from the device
    // calibration on first use and cached. All functions return nullptr on
    // failure and fill outW/outH on success.
    //
    // transformDepthToColor()  — warps the depth image into the color
    //                            camera's resolution (depth-to-color).
    // transformColorToDepth()  — warps the color image into the depth
    //                            camera's resolution (color-to-depth).
    // depthToPointCloud()      — XYZ point cloud from the depth image, in
    //                            the depth camera's coordinate system.
    //                            outW*outH points, each {float x,y,z}.
    // colorizedPointCloud()    — XYZRGB point cloud: depth-to-color aligned
    //                            depth → point cloud in color camera space,
    //                            with color from the color image. Each point
    //                            is {float x,y,z; uint8_t r,g,b} (24 bytes).
    // ------------------------------------------------------------------
    std::shared_ptr<Buffer> transformDepthToColor(int& outW, int& outH);
    std::shared_ptr<Buffer> transformColorToDepth(int& outW, int& outH);
    std::shared_ptr<Buffer> depthToPointCloud(int& outW, int& outH);
    std::shared_ptr<Buffer> colorizedPointCloud(int& outW, int& outH);

    // ------------------------------------------------------------------
    // MKV recording (gated by SPLATSHOP_HAS_K4ARECORD).
    //
    // startRecording() creates the .mkv file, writes the header, and enables
    // capture writing in the polling thread. stopRecording() flushes and
    // closes the file. isRecording() reports the current state.
    // ------------------------------------------------------------------
    bool startRecording(const K4aRecordConfig& cfg);
    void stopRecording();
    bool isRecording() const;
    uint64_t getRecordedFrameCount() const;

    // ------------------------------------------------------------------
    // MKV playback (gated by SPLATSHOP_HAS_K4ARECORD).
    //
    // openPlayback() opens a .mkv file for reading. closePlayback() closes
    // it. playbackGetNextCapture() reads the next capture sequentially
    // (returns false at EOF). playbackSeek() seeks to a timestamp.
    // playbackGetLength() returns the recording length in microseconds.
    // ------------------------------------------------------------------
    bool openPlayback(const std::string& path);
    void closePlayback();
    bool isOpenPlayback() const;
    bool playbackGetNextCapture(std::shared_ptr<K4aFrame>& out);
    bool playbackSeek(int64_t timeUs);
    int64_t playbackGetLength() const;

    // Diagnostic: approximate frames-per-second measured on the polling
    // thread. Returns 0 if not streaming.
    float getMeasuredFps() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;

    // Polling-thread entry point: loops k4a_device_get_capture() and
    // publishes the latest K4aFrame under impl->frameMutex.
    void captureLoop();
};

} // namespace k4a
