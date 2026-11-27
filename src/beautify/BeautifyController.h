#pragma once

// BeautifyController.h — host-side orchestrator for beautify operations.
//
// Responsibilities:
//   1. Auto-detect segment boundaries from a splat model's AABB.
//   2. Apply a DeformationParams to a node (upload segments → launch
//      CUDA kernel).
//   3. Create / restore / release position snapshots for undo/redo.

#include <cuda_runtime.h>
#include <cuda.h>
#include <unordered_map>

#include "BeautifyTypes.h"
#include "../scene/SNSplats.h"
#include "../scene/Scene.h"

namespace beautify {

class BeautifyController {
public:
	// ---- Segment auto-detection ---------------------------------------

	/// Fill `out` with segment boundaries derived from `node`'s AABB
	/// and the given `target` type.  Preset scales are 1.0 — the user
	/// adjusts them via the GUI.
	/// Returns the populated DeformationParams.
	static DeformationParams autoDetectSegments(
		SNSplats* node, TargetType target,
		MainAxis axis = MainAxis::Z);

	/// Convenience: detect and immediately apply.
	static void autoDetectAndApply(SNSplats* node, TargetType target,
		MainAxis axis = MainAxis::Z,
		CUstream stream = 0);

	// ---- Deformation application --------------------------------------

	/// Apply `params` to `node`'s dmng.data.position buffer in-place.
	/// Segments are copied to a short-lived device buffer and then
	/// the beautify CUDA kernel is launched on the given stream.
	/// Requires: `node->dmng.data.count > 0` and
	///           `params.numSegments > 0`.
	static void applyDeformation(
		SNSplats* node,
		const DeformationParams& params,
		CUstream stream = 0);

	// ---- Snapshot (undo/redo) -----------------------------------------

	struct Snapshot {
		CUdeviceptr positionBackup = 0;
		uint64_t    splatCount     = 0;
		bool        valid          = false;
	};

	/// Allocate device memory and copy current positions into it.
	static Snapshot createSnapshot(SNSplats* node);

	/// Copy snapshot back into the node's position buffer.
	static void restoreSnapshot(SNSplats* node, const Snapshot& snap);

	/// Free device memory held by the snapshot.
	static void releaseSnapshot(Snapshot& snap);

	// ---- Preset helpers -----------------------------------------------

	/// Load a BodyPreset into a DeformationParams, scaling segment
	/// boundaries to fit the model's AABB.
	static DeformationParams fromPreset(
		SNSplats* node, const BodyPreset& preset,
		TargetType target,
		MainAxis axis = MainAxis::Z);

private:
	/// Compute the bounding box of `node`'s splats (host-readback from
	/// device position buffer after a sync point).  Returns an empty
	/// box ({0,0,0}→{0,0,0}) when count == 0.
	static Box3 computeAABB(SNSplats* node);
};

} // namespace beautify
