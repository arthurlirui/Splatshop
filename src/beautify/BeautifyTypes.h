#pragma once

// BeautifyTypes.h — shared data structures for the beautify module.
//
// Defines segment descriptors, deformation parameters, factory presets,
// and target-type enumeration used by the controller, action, and CUDA
// kernel.  All types are plain POD / trivially-copyable so they can be
// passed directly to device buffers.

#include <cstdint>
#include <glm/glm.hpp>

namespace beautify {

// ---- Target type -------------------------------------------------------

enum class TargetType : uint8_t {
	FullBody  = 0,   // head + torso + arms + legs
	UpperBody = 1,   // head + torso + arms
	LowerBody = 2,   // legs
	Face      = 3,   // facial thirds
	Head      = 4,   // whole head
};

// ---- Main axis ---------------------------------------------------------
// Splatshop uses a right-handed coordinate system with Z-up, so
// "height" is measured along Z.  X = left-right, Y = depth.
enum class MainAxis : uint8_t {
	X = 0,
	Y = 1,
	Z = 2,
};

// ---- A single deformable segment --------------------------------------
//
// y_low  : lower boundary along main axis
// y_high : upper boundary
// y_anchor : reference point for scaling (splats near the anchor stay put)
// scale  : multiplier (>1 stretches, <1 compresses, 1 = identity)
// transitionWidth : width of the smooth-transition zone below y_high
struct BeautifySegment {
	float y_low            = 0.0f;
	float y_high           = 0.0f;
	float y_anchor         = 0.0f;
	float scale            = 1.0f;
	float transitionWidth  = 0.0f;
};

// ---- Complete deformation parameters ----------------------------------
struct DeformationParams {
	TargetType target         = TargetType::FullBody;
	MainAxis   mainAxis       = MainAxis::Z;
	bool       preserveVolume = false;  // inversely scale X/Y when true

	BeautifySegment segments[8];
	uint32_t          numSegments = 0;
};

// ---- Named preset (body / face) ---------------------------------------
struct BodyPreset {
	const char*     name;
	BeautifySegment segments[8];
	uint32_t        numSegments;
};

// =====================================================================
//  Factory presets  — convenient starting points for the GUI
// =====================================================================
namespace presets {

// ---- Ideal 9-head body proportion (height-normalized to [0,1]) --------
//
//  head   : 0.889 – 1.000   (scale 0.92 → slightly smaller head)
//  torso  : 0.444 – 0.889   (upper + lower torso combined)
//  thighs : 0.222 – 0.444
//  calves : 0.111 – 0.222
//  feet   : 0.000 – 0.111
inline BodyPreset ideal9HeadBody() {
	BodyPreset p;
	p.name = "Ideal 9-Head Body";
	p.numSegments = 5;

	// feet
	p.segments[0] = {0.000f, 0.111f, 0.000f, 1.00f, 0.02f};
	// calves
	p.segments[1] = {0.111f, 0.333f, 0.111f, 1.25f, 0.03f};
	// thighs
	p.segments[2] = {0.333f, 0.556f, 0.333f, 1.05f, 0.03f};
	// torso
	p.segments[3] = {0.556f, 0.889f, 0.556f, 1.00f, 0.03f};
	// head
	p.segments[4] = {0.889f, 1.000f, 0.889f, 0.92f, 0.02f};

	return p;
}

// ---- Golden-ratio face thirds (height-normalized to [0,1]) ------------
//
//  upper (forehead) : 0.667 – 1.000   (33 %)
//  mid   (eyes/nose): 0.333 – 0.667   (33 %)
//  lower (mouth/chin):0.000 – 0.333   (33 %)
//
// The default scales are 1.0; the artist tweaks them.
// The "golden" lower-third is slightly compressed (0.92) to simulate
// a heart-shaped / tapered chin.
inline BodyPreset goldenFaceRatio() {
	BodyPreset p;
	p.name = "Golden Face Ratio";
	p.numSegments = 3;

	p.segments[0] = {0.000f, 0.333f, 0.000f, 0.92f, 0.02f}; // lower
	p.segments[1] = {0.333f, 0.667f, 0.333f, 1.00f, 0.02f}; // mid
	p.segments[2] = {0.667f, 1.000f, 1.000f, 1.00f, 0.02f}; // upper

	return p;
}

// ---- Simple 3-segment full-body (quick start) ------------------------
inline BodyPreset simple3SegmentBody() {
	BodyPreset p;
	p.name = "Simple 3-Segment Body";
	p.numSegments = 3;

	// legs
	p.segments[0] = {0.000f, 0.500f, 0.000f, 1.00f, 0.04f};
	// torso
	p.segments[1] = {0.500f, 0.850f, 0.500f, 1.00f, 0.04f};
	// head
	p.segments[2] = {0.850f, 1.000f, 0.850f, 1.00f, 0.03f};

	return p;
}

// ---- Slim-waist / hourglass preset ------------------------------------
inline BodyPreset slimWaistBody() {
	BodyPreset p;
	p.name = "Slim Waist (Hourglass)";
	p.numSegments = 4;

	// legs
	p.segments[0] = {0.000f, 0.500f, 0.000f, 1.10f, 0.04f};
	// lower torso (waist)
	p.segments[1] = {0.500f, 0.650f, 0.500f, 1.00f, 0.03f};
	// upper torso (chest/shoulders)
	p.segments[2] = {0.650f, 0.850f, 0.850f, 1.00f, 0.03f};
	// head
	p.segments[3] = {0.850f, 1.000f, 0.850f, 0.95f, 0.02f};

	return p;
}

} // namespace presets
} // namespace beautify
