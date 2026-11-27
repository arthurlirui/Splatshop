#pragma once

// K4aTypes.h
//
// OrbbecSDK-K4A-Wrapper module — public data types.
//
// These types describe the user-facing parameters and the host-side frame
// payload of the K4A capture module. When the K4A Wrapper is available
// (SPLATSHOP_HAS_K4A defined) the wrapper's own enumerations are reused
// directly so the values can never drift from the headers; when the wrapper
// is absent the module compiles to empty stubs and local enums provide
// ABI-compatible fallback values.
//
// The K4A Wrapper reimplements the Azure Kinect Sensor SDK (K4A) C API on
// top of OrbbecSDK, so the types here mirror the K4A structs:
// k4a_device_configuration_t, k4a_image_format_t, k4a_color_resolution_t,
// k4a_depth_mode_t, k4a_fps_t, k4a_wired_sync_mode_t.

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "unsuck.hpp"   // Buffer

// When the wrapper is present, pull in its enum / struct definitions so we
// can reuse k4a_image_format_t / k4a_color_resolution_t / k4a_depth_mode_t /
// k4a_fps_t / k4a_wired_sync_mode_t / k4a_calibration_t directly.
#ifdef SPLATSHOP_HAS_K4A
#include <k4a/k4a.h>
#endif
#ifdef SPLATSHOP_HAS_K4ARECORD
#include <k4arecord/record.h>
#include <k4arecord/playback.h>
#endif

namespace k4a {

// ---------------------------------------------------------------------------
// When the wrapper is absent, mirror the K4A enum values so the GUI panels
// (combo indices, config structs) compile either way. These integers match
// the K4A SDK definitions in k4atypes.h.
// ---------------------------------------------------------------------------
#ifndef SPLATSHOP_HAS_K4A
enum k4a_image_format_t : int {
    K4A_IMAGE_FORMAT_COLOR_MJPG   = 0,
    K4A_IMAGE_FORMAT_COLOR_NV12   = 1,
    K4A_IMAGE_FORMAT_COLOR_YUY2   = 2,
    K4A_IMAGE_FORMAT_COLOR_BGRA32 = 3,
    K4A_IMAGE_FORMAT_DEPTH16      = 4,
    K4A_IMAGE_FORMAT_IR16         = 5,
    K4A_IMAGE_FORMAT_CUSTOM8      = 6,
    K4A_IMAGE_FORMAT_CUSTOM16     = 7,
    K4A_IMAGE_FORMAT_CUSTOM       = 8,
};
enum k4a_color_resolution_t : int {
    K4A_COLOR_RESOLUTION_OFF   = 0,
    K4A_COLOR_RESOLUTION_720P  = 1,
    K4A_COLOR_RESOLUTION_1080P = 2,
    K4A_COLOR_RESOLUTION_1440P = 3,
    K4A_COLOR_RESOLUTION_1536P = 4,
    K4A_COLOR_RESOLUTION_2160P = 5,
    K4A_COLOR_RESOLUTION_3072P = 6,
};
enum k4a_depth_mode_t : int {
    K4A_DEPTH_MODE_OFF            = 0,
    K4A_DEPTH_MODE_NFOV_2X2BINNED = 1,
    K4A_DEPTH_MODE_NFOV_UNBINNED  = 2,
    K4A_DEPTH_MODE_WFOV_2X2BINNED = 3,
    K4A_DEPTH_MODE_WFOV_UNBINNED  = 4,
    K4A_DEPTH_MODE_PASSIVE_IR     = 5,
};
enum k4a_fps_t : int {
    K4A_FRAMES_PER_SECOND_5  = 0,
    K4A_FRAMES_PER_SECOND_15 = 1,
    K4A_FRAMES_PER_SECOND_30 = 2,
};
enum k4a_wired_sync_mode_t : int {
    K4A_WIRED_SYNC_MODE_STANDALONE  = 0,
    K4A_WIRED_SYNC_MODE_MASTER      = 1,
    K4A_WIRED_SYNC_MODE_SUBORDINATE = 2,
};
#endif // SPLATSHOP_HAS_K4A

// ---------------------------------------------------------------------------
// Wired-sync mode wrapper (keeps the GUI decoupled from the raw K4A enum).
// ---------------------------------------------------------------------------
enum K4aSyncMode : int {
    K4A_SYNC_STANDALONE  = 0,
    K4A_SYNC_MASTER      = 1,
    K4A_SYNC_SUBORDINATE = 2,
};

// ---------------------------------------------------------------------------
// Device enumeration result (no SDK handle retained).
// ---------------------------------------------------------------------------
struct K4aDeviceInfo {
    std::string name;
    std::string serialNumber;
    uint32_t    index = 0;
};

// ---------------------------------------------------------------------------
// Stream configuration. Mirrors k4a_device_configuration_t but without the
// SDK struct dependency. colorRes == K4A_COLOR_RESOLUTION_OFF disables color;
// depthMode == K4A_DEPTH_MODE_OFF disables depth (and IR).
// ---------------------------------------------------------------------------
struct K4aStreamConfig {
    k4a_image_format_t       colorFormat       = K4A_IMAGE_FORMAT_COLOR_MJPG;
    k4a_color_resolution_t   colorRes          = K4A_COLOR_RESOLUTION_1080P;
    k4a_depth_mode_t         depthMode         = K4A_DEPTH_MODE_NFOV_UNBINNED;
    k4a_fps_t                fps               = K4A_FRAMES_PER_SECOND_30;
    bool                     synchronizedImagesOnly = true;
    bool                     disableStreamingIndicator = false;
    int32_t                  depthDelayOffColorUsec = 0;
    K4aSyncMode              syncMode          = K4A_SYNC_STANDALONE;
    uint32_t                 subordinateDelayOffMasterUsec = 0;
};

// ---------------------------------------------------------------------------
// A single synchronized frame held in host memory.
//
// colorData: pixel buffer for the color image (layout depends on colorFormat).
// depthData: uint16_t per pixel (K4A_IMAGE_FORMAT_DEPTH16); depth_mm = pixel.
// irData:    uint16_t per pixel (K4A_IMAGE_FORMAT_IR16).
//
// A field is nullptr / zero when the corresponding stream is disabled or the
// capture did not contain that image.
// ---------------------------------------------------------------------------
struct K4aFrame {
    std::shared_ptr<Buffer> colorData = nullptr;
    int   colorWidth  = 0;
    int   colorHeight = 0;
    int   colorStrideBytes = 0;
    k4a_image_format_t colorFormat = K4A_IMAGE_FORMAT_COLOR_MJPG;

    std::shared_ptr<Buffer> depthData = nullptr;
    int   depthWidth  = 0;
    int   depthHeight = 0;

    std::shared_ptr<Buffer> irData = nullptr;
    int   irWidth  = 0;
    int   irHeight = 0;

    uint64_t timestampUs = 0;   // device timestamp
    uint64_t frameIndex  = 0;
};

// ---------------------------------------------------------------------------
// IMU sample (gyroscope + accelerometer + temperature).
// ---------------------------------------------------------------------------
struct K4aImuSample {
    float temperature = 0.f;     // degrees Celsius
    float accX = 0.f, accY = 0.f, accZ = 0.f;     // m/s^2
    float gyroX = 0.f, gyroY = 0.f, gyroZ = 0.f;  // rad/s
    uint64_t accTimeUs  = 0;
    uint64_t gyroTimeUs = 0;
};

// ---------------------------------------------------------------------------
// Recording configuration (MKV output). The color/depth/fps settings should
// match the active stream config used to start the cameras.
// ---------------------------------------------------------------------------
struct K4aRecordConfig {
    std::string             filePath;
    bool                    recordImu = false;
    K4aStreamConfig         streamCfg;   // color/depth/fps/sync settings
};

} // namespace k4a
