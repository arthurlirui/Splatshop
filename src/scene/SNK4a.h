#pragma once

// SNK4a.h
//
// A live RGBD point-cloud scene node backed by a K4A Wrapper device.
//
// SNK4a derives from SNPoints so it reuses the existing point rendering path
// (HQS renderer) and the PointDataManager device buffers. Like SNOrbbec,
// this node represents a *recurring* per-frame cloud: every captured frame
// replaces the whole point set. The host fills `points->position` /
// `points->color` from the latest K4aFrame (see SplatEditor_update.h) and the
// update loop uploads the entire buffer each frame.
//
// The actual K4A SDK interaction (device, capture, transformation) lives in
// K4aCapture; this node only holds the produced point data and the
// signalling state used by the main-thread upload branch.

#include <atomic>
#include <algorithm>
#include <cstring>

#include "SNPoints.h"

#ifdef SPLATSHOP_HAS_K4A
#include "camera/K4aTypes.h"
#endif

struct SNK4a : public SNPoints {

	// Set by the main thread when a new point cloud has been copied into
	// points->position / points->color; cleared once the GPU upload for
	// that frame is dispatched. The upload branch in SplatEditor_update.h
	// watches this flag.
	std::atomic<bool> frameReady{false};

	// Frame index of the last point cloud fed into loadPointCloud(), used by
	// the GUI to skip re-uploading when getLatestFrame() returns the same
	// frame across multiple GUI ticks.
	uint64_t lastFrameIndex = 0;

	// Fixed point capacity. The host buffers are pre-allocated to this size
	// on the first frame so we can reuse them without reallocation.
	int64_t capacity = 0;

	// Self-contained orbit camera for the K4A Point Cloud display panel.
	// This is independent of GLRenderer::camera so the panel can orbit the
	// live stream without disturbing the main 3D viewport.
	float pcYaw = 0.0f;
	float pcPitch = 0.0f;
	float pcRadius = 2.0f;
	glm::vec3 pcTarget = glm::vec3(0.0f);
	bool pcCameraInited = false;          // set once the first AABB frame is framed

	SNK4a(string name) : SNPoints(name) {
		this->points = make_shared<Points>();
		this->points->name = name;
		this->points->bytesPerPoint = 16;
		this->points->headerSize = 0;
		this->manager.data.transform = points->world;
	}

	uint64_t getGpuMemoryUsage() override {
		return manager.getGpuMemoryUsage();
	}

	Box3 getBoundingBox() override {
		return {manager.data.min, manager.data.max};
	}

#ifdef SPLATSHOP_HAS_K4A
	// Copy a freshly generated colorized point cloud into the host buffers.
	// `xyzrgb` is the packed point buffer from K4aCapture::colorizedPointCloud():
	// an array of {float x, y, z; uint8_t r, g, b} per point (15 bytes/point).
	// Called on the main thread.
	void loadPointCloud(const uint8_t* xyzrgb, int64_t pointCount) {
		if (pointCount <= 0 || xyzrgb == nullptr) return;

		constexpr int64_t stride   = sizeof(float) * 3 + 3; // 15 bytes: xyz(12) + rgb(3)
		constexpr int64_t posBytes = sizeof(float) * 3;

		// (Re)allocate host buffers when the capacity changes.
		if (capacity != pointCount) {
			points->position = make_shared<Buffer>(posBytes * pointCount);
			points->color    = make_shared<Buffer>(4ll * pointCount);
			capacity = pointCount;
			points->numPoints       = pointCount;
			points->numPointsLoaded = pointCount;
		}

		auto* dstPos = reinterpret_cast<uint8_t*>(points->position->data);
		auto* dstCol = reinterpret_cast<uint8_t*>(points->color->data);
		const uint8_t* src = xyzrgb;
		for (int64_t i = 0; i < pointCount; ++i) {
			const uint8_t* p = src + stride * i;
			// position: 3 floats (x, y, z)
			std::memcpy(dstPos + posBytes * i, p, posBytes);
			// color: r,g,b are uint8; add 0xff alpha.
			uint8_t rgba[4] = { p[12], p[13], p[14], 0xff };
			std::memcpy(dstCol + 4ll * i, rgba, 4);
		}

		frameReady.store(true);
	}
#endif // SPLATSHOP_HAS_K4A
};
