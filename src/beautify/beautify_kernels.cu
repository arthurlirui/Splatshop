// beautify_kernels.cu — CUDA kernel for segmental proportional deformation.
//
// kernel_beautify_segmental
//   Applies per-segment scaling along a main axis to all splats in a single
//   pass.  Each thread handles one splat, traversing the (short) segment
//   array to compute a new position and optionally compensated scale.
//
//   Complexity:  O(splatCount × numSegments) per kernel call.
//   numSegments typically ≤ 8, so the per-splat work is a handful of FMAs.
//
// Launched from BeautifyController::applyDeformation via
// prog_gaussians_editing->launch("kernel_beautify_segmental", ...).

#define CUB_DISABLE_BF16_SUPPORT

#define GLM_FORCE_CUDA
#define CUDA_VERSION 12000

namespace std {
	using size_t = ::size_t;
};
using namespace std;

#include "./libs/glm/glm/glm.hpp"

#include "./utils.cuh"
#include "./HostDeviceInterface.h"
#include "./math.cuh"

namespace cg = cooperative_groups;

using glm::vec3;
using glm::vec4;
using glm::mat4;
using glm::mix;   // glm overloads mix(vec3, vec3, float)

// Forward-declare the CPU-side segment type — must match BeautifyTypes.h
// exactly.  We duplicate it here to avoid pulling host-only headers into
// the CUDA compilation unit.
struct BeautifySegmentDevice {
	float y_low;
	float y_high;
	float y_anchor;
	float scale;
	float transitionWidth;
};

// =========================================================================
//  kernel_beautify_segmental
// =========================================================================
//
// Parameters (all passed as device pointers or trivial scalars):
//   splatCount    [in]     number of splats
//   positions     [in/out] vec3[splatCount] — modified in place
//   scales        [in/out] vec3[splatCount] — modified when preserveVolume
//   d_segments    [in]     BeautifySegmentDevice[numSegments]
//   numSegments   [in]     ≤ 8
//   mainAxis      [in]     0=X, 1=Y, 2=Z
//   preserveVolume[in]     0 or 1 — if 1, inversely scale X/Y
// =========================================================================
extern "C" __global__
void kernel_beautify_segmental(
	uint32_t splatCount,
	vec3* positions,
	vec3* scales,
	const BeautifySegmentDevice* d_segments,
	uint32_t numSegments,
	uint32_t mainAxis,
	uint32_t preserveVolume
) {
	uint32_t i = cg::this_grid().thread_rank();
	if (i >= splatCount) return;

	vec3 p  = positions[i];
	vec3 sc = scales[i];

	// Read the coordinate along the chosen main axis.
	float py = (&p.x)[mainAxis];
	float original_py = py;

	float accumulatedDisplacement = 0.0f;
	float volumeCompensation      = 1.0f; // only used when preserveVolume

	for (uint32_t k = 0; k < numSegments; k++) {
		BeautifySegmentDevice seg = d_segments[k];
		float segHeight = seg.y_high - seg.y_low;

		if (segHeight <= 0.0f) continue;

		if (py < seg.y_low) {
			// Above this segment — no effect.
			continue;
		}

		if (py <= seg.y_high) {
			// ---- Inside the segment ----------------------------------
			//
			// Scale the main-axis coordinate relative to the anchor point,
			// then add the accumulated displacement from segments below.
			float ref   = seg.y_anchor;
			float new_py = ref + seg.scale * (py - ref);
			new_py      += accumulatedDisplacement;
			(&p.x)[mainAxis] = new_py;

			if (preserveVolume) {
				// Volume preservation: if the segment is stretched
				// vertically (scale > 1), compress X/Y proportionally.
				// We use the reciprocal of the segment scale (clamped
				// to avoid degenerate values).
				float vs = seg.scale > 0.001f
					? 1.0f / sqrtf(seg.scale)
					: 1.0f;
				volumeCompensation *= vs;
			}
			goto apply_volume_and_store;
		}

		// ---- Transition zone (just below the segment) -----------------
		float transEnd = seg.y_high + seg.transitionWidth;
		if (py <= transEnd && seg.transitionWidth > 0.0f) {
			float t = (py - seg.y_high) / seg.transitionWidth;
			// smoothstep: 3t² − 2t³
			t = t * t * (3.0f - 2.0f * t);

			// Fully deformed coordinate at the segment's lower edge.
			float fullyDeformed = seg.y_high
				+ seg.scale * (seg.y_high - seg.y_low)
				+ accumulatedDisplacement;
			float undeformed    = py + accumulatedDisplacement;

			float new_py = (1.0f - t) * fullyDeformed + t * undeformed;
			(&p.x)[mainAxis] = new_py;

			// Blend the displacement that passes to further-below segments.
			float displacement = (seg.scale - 1.0f) * segHeight;
			accumulatedDisplacement += (1.0f - t) * displacement;

			if (preserveVolume) {
				float vs = seg.scale > 0.001f
					? 1.0f / sqrtf(seg.scale)
					: 1.0f;
				// volume effect fades across the transition
				float blendedVs = (1.0f - t) * vs + t * 1.0f;
				volumeCompensation *= blendedVs;
			}
			goto apply_volume_and_store;
		}

		// ---- Fully below the segment ---------------------------------
		//
		// Accumulate the total displacement this segment contributes
		// and move on to the next segment.
		float displacement = (seg.scale - 1.0f) * segHeight;
		accumulatedDisplacement += displacement;

		if (preserveVolume) {
			float vs = seg.scale > 0.001f
				? 1.0f / sqrtf(seg.scale)
				: 1.0f;
			volumeCompensation *= vs;
		}
		// continue checking lower segments
	}

	// ---- Splat is below *all* segments — apply accumulated displacement.
	(&p.x)[mainAxis] = py + accumulatedDisplacement;

apply_volume_and_store:
	if (preserveVolume && volumeCompensation != 1.0f) {
		// Apply volume compensation to off-axis dimensions.
		// Avoids artefacts at extreme values.
		float vc = fmaxf(0.1f, fminf(volumeCompensation, 10.0f));
		if (mainAxis == 0) { p.y *= vc; p.z *= vc; }
		else if (mainAxis == 1) { p.x *= vc; p.z *= vc; }
		else { p.x *= vc; p.y *= vc; }

#if 0
		// Optional: also update the splat's stored scale so that the
		// rendering covariance stays consistent with the positional
		// change.  Enable when visual tests show it is necessary.
		if (mainAxis == 0) { sc.y *= vc; sc.z *= vc; }
		else if (mainAxis == 1) { sc.x *= vc; sc.z *= vc; }
		else { sc.x *= vc; sc.y *= vc; }
		scales[i] = sc;
#endif
	}

	positions[i] = p;
	// scales[i] is left unchanged unless the block above is enabled.
}
