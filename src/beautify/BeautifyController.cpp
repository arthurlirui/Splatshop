#include "BeautifyController.h"

#include "../SplatEditor.h"
#include "../common.h"

namespace beautify {

// =========================================================================
//  Segment auto-detection
// =========================================================================

DeformationParams BeautifyController::autoDetectSegments(
	SNSplats* node, TargetType target, MainAxis axis)
{
	DeformationParams out;
	out.target    = target;
	out.mainAxis  = axis;
	out.numSegments = 0;

	if (!node || node->dmng.data.count == 0) {
		println("[Beautify] autoDetectSegments: node is null or empty");
		return out;
	}

	Box3 aabb = computeAABB(node);
	float lo  = (&aabb.min.x)[static_cast<int>(axis)];
	float hi  = (&aabb.max.x)[static_cast<int>(axis)];
	float height = hi - lo;

	if (height <= 0.0f) {
		println("[Beautify] autoDetectSegments: zero-height model");
		return out;
	}

	auto addSeg = [&](float relLow, float relHigh, float relAnchor,
	                  float scale, float transWidthRel) {
		if (out.numSegments >= 8) return;
		auto& s        = out.segments[out.numSegments++];
		s.y_low         = lo + relLow   * height;
		s.y_high        = lo + relHigh  * height;
		s.y_anchor      = lo + relAnchor * height;
		s.scale         = scale;
		s.transitionWidth = transWidthRel * height;
	};

	switch (target) {

	case TargetType::FullBody:
		// 5 segments: feet (0-10%), calves (10-30%), thighs (30-50%),
		//             torso (50-85%), head (85-100%)
		addSeg(0.00f, 0.10f, 0.00f, 1.00f, 0.02f);
		addSeg(0.10f, 0.30f, 0.10f, 1.00f, 0.03f);
		addSeg(0.30f, 0.50f, 0.30f, 1.00f, 0.03f);
		addSeg(0.50f, 0.85f, 0.50f, 1.00f, 0.03f);
		addSeg(0.85f, 1.00f, 0.85f, 1.00f, 0.02f);
		break;

	case TargetType::UpperBody:
		// 3 segments: abdomen (50-65%), chest (65-85%), head (85-100%)
		addSeg(0.50f, 0.65f, 0.50f, 1.00f, 0.03f);
		addSeg(0.65f, 0.85f, 0.85f, 1.00f, 0.03f);
		addSeg(0.85f, 1.00f, 0.85f, 1.00f, 0.02f);
		break;

	case TargetType::LowerBody:
		// 3 segments: feet (0-10%), calves (10-30%), thighs (30-50%)
		addSeg(0.00f, 0.10f, 0.00f, 1.00f, 0.02f);
		addSeg(0.10f, 0.30f, 0.10f, 1.00f, 0.03f);
		addSeg(0.30f, 0.50f, 0.30f, 1.00f, 0.03f);
		break;

	case TargetType::Face:
		// 3 equal thirds
		addSeg(0.00f, 0.333f, 0.000f, 1.00f, 0.02f); // lower
		addSeg(0.333f, 0.667f, 0.333f, 1.00f, 0.02f); // mid
		addSeg(0.667f, 1.000f, 1.000f, 1.00f, 0.02f); // upper
		break;

	case TargetType::Head:
		// single segment for whole-head scaling
		addSeg(0.85f, 1.00f, 0.85f, 1.00f, 0.02f);
		break;
	}

	println("[Beautify] autoDetectSegments: {} segments detected "
	        "(height={:.3f})", out.numSegments, height);
	return out;
}

void BeautifyController::autoDetectAndApply(
	SNSplats* node, TargetType target, MainAxis axis, CUstream stream)
{
	if (!node) return;
	DeformationParams p = autoDetectSegments(node, target, axis);
	applyDeformation(node, p, stream);
}

// =========================================================================
//  Deformation application
// =========================================================================

void BeautifyController::applyDeformation(
	SNSplats* node, const DeformationParams& params, CUstream stream)
{
	if (!node || node->dmng.data.count == 0) {
		println("[Beautify] applyDeformation: invalid node");
		return;
	}
	if (params.numSegments == 0) {
		println("[Beautify] applyDeformation: zero segments");
		return;
	}

	auto editor = SplatEditor::instance;
	uint32_t splatCount = node->dmng.data.count;
	auto data = node->dmng.data;

	// Upload segments to a short-lived device buffer.
	constexpr size_t MAX_SEGMENTS = 8;
	BeautifySegment h_segments[MAX_SEGMENTS];
	uint32_t count = params.numSegments;
	for (uint32_t i = 0; i < count; i++) {
		h_segments[i] = params.segments[i];
	}

	CUdeviceptr d_segments = 0;
	size_t segBytes = sizeof(BeautifySegment) * count;
	cuMemAlloc(&d_segments, segBytes);
	cuMemcpyHtoDAsync(d_segments, h_segments, segBytes, stream);

	uint32_t mainAxis = static_cast<uint32_t>(params.mainAxis);
	uint32_t preserveVol = params.preserveVolume ? 1u : 0u;

	void* args[] = {
		&splatCount,
		&data.position,
		&data.scale,
		&d_segments,
		&count,
		&mainAxis,
		&preserveVol,
	};

	editor->prog_beautify->launch(
		"kernel_beautify_segmental", args, splatCount, stream);

	// Clean up the temporary segment buffer after kernel completes.
	// We don't synchronise here; the caller may wait on an event
	// attached to the stream.
	cuMemFreeAsync(d_segments, stream);

	println("[Beautify] applyDeformation: applied to {:L} splats",
	        splatCount);
}

// =========================================================================
//  Snapshots
// =========================================================================

BeautifyController::Snapshot BeautifyController::createSnapshot(
	SNSplats* node)
{
	Snapshot snap{};
	if (!node || node->dmng.data.count == 0) return snap;

	uint64_t count = node->dmng.data.count;
	uint64_t bytes = count * sizeof(glm::vec3);

	CUdeviceptr backup = 0;
	CUresult err = cuMemAlloc(&backup, bytes);
	if (err != CUDA_SUCCESS) {
		println("[Beautify] createSnapshot: allocation failed ({} bytes)",
		        bytes);
		return snap;
	}

	cuMemcpyDtoD(backup, (CUdeviceptr)node->dmng.data.position, bytes);

	snap.positionBackup = backup;
	snap.splatCount     = count;
	snap.valid          = true;
	return snap;
}

void BeautifyController::restoreSnapshot(
	SNSplats* node, const Snapshot& snap)
{
	if (!node || !snap.valid || snap.positionBackup == 0) return;
	if (snap.splatCount != node->dmng.data.count) {
		println("[Beautify] restoreSnapshot: count mismatch "
		        "(snap={} node={})", snap.splatCount,
		        node->dmng.data.count);
		return;
	}

	uint64_t bytes = snap.splatCount * sizeof(glm::vec3);
	cuMemcpyDtoD((CUdeviceptr)node->dmng.data.position,
	             snap.positionBackup, bytes);
}

void BeautifyController::releaseSnapshot(Snapshot& snap)
{
	if (snap.positionBackup) {
		cuMemFree(snap.positionBackup);
		snap.positionBackup = 0;
	}
	snap.splatCount = 0;
	snap.valid      = false;
}

// =========================================================================
//  Preset → DeformationParams
// =========================================================================

DeformationParams BeautifyController::fromPreset(
	SNSplats* node, const BodyPreset& preset, TargetType target,
	MainAxis axis)
{
	DeformationParams out;
	out.target      = target;
	out.mainAxis    = axis;
	out.numSegments = preset.numSegments;

	// Scale segment boundaries to the node's bounding box.
	if (node && node->dmng.data.count > 0) {
		Box3 aabb = computeAABB(node);
		float lo  = (&aabb.min.x)[static_cast<int>(axis)];
		float hi  = (&aabb.max.x)[static_cast<int>(axis)];
		float height = hi - lo;

		if (height > 0.0f) {
			for (uint32_t i = 0; i < preset.numSegments; i++) {
				out.segments[i]           = preset.segments[i];
				out.segments[i].y_low     = lo + preset.segments[i].y_low  * height;
				out.segments[i].y_high    = lo + preset.segments[i].y_high * height;
				out.segments[i].y_anchor  = lo + preset.segments[i].y_anchor * height;
				out.segments[i].transitionWidth = preset.segments[i].transitionWidth * height;
			}
		} else {
			// Zero height — copy raw (caller can still tweak).
			for (uint32_t i = 0; i < preset.numSegments; i++) {
				out.segments[i] = preset.segments[i];
			}
		}
	} else {
		// No node — raw copy.
		for (uint32_t i = 0; i < preset.numSegments; i++) {
			out.segments[i] = preset.segments[i];
		}
	}

	return out;
}

// =========================================================================
//  AABB computation (host-side readback after GPU kernel)
// =========================================================================

Box3 BeautifyController::computeAABB(SNSplats* node)
{
	if (!node || node->dmng.data.count == 0)
		return Box3{glm::vec3(0), glm::vec3(0)};

	auto editor = SplatEditor::instance;
	auto data   = node->dmng.data;
	uint32_t count = data.count;

	// Allocate device memory for the bounding box result (2 × vec3).
	CUdeviceptr d_aabb = 0;
	cuMemAlloc(&d_aabb, 2 * sizeof(glm::vec3));

	// Initialise min to +inf and max to -inf on device.
	glm::vec3 initMin( 1e30f,  1e30f,  1e30f);
	glm::vec3 initMax(-1e30f, -1e30f, -1e30f);
	cuMemcpyHtoD(d_aabb,                &initMin, sizeof(glm::vec3));
	cuMemcpyHtoD(d_aabb + sizeof(glm::vec3), &initMax, sizeof(glm::vec3));

	bool selectAll = true;
	void* args[] = {&editor->launchArgs, &data, &d_aabb, &selectAll};
	editor->prog_gaussians_editing->launch(
		"kernel_compute_boundingbox", args, count);

	cuCtxSynchronize();

	glm::vec3 h_aabb[2];
	cuMemcpyDtoH(h_aabb, d_aabb, 2 * sizeof(glm::vec3));
	cuMemFree(d_aabb);

	return Box3{h_aabb[0], h_aabb[1]};
}

} // namespace beautify
