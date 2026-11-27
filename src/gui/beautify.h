// gui/beautify.h — beautify module GUI panel
//
// Shows target-type selection, presets, per-segment scale sliders,
// and Apply / Preview / Reset buttons.  Works with whichever
// SNSplats node is currently selected in the layer list.

#pragma once

#include "../beautify/BeautifyTypes.h"
#include "../beautify/BeautifyController.h"
#include "../beautify/BeautifyAction.h"

#include "imutils.h"

void SplatEditor::makeBeautifyPanel() {

	auto editor  = SplatEditor::instance;
	auto& settings = editor->settings;

	if (!settings.showBeautifyPanel) return;

	// ---- Window placement --------------------------------------------
	ImVec2 windowSize = {380, 480};
	ImGui::SetNextWindowPos({
		GLRenderer::width - windowSize.x - 10,
		30,
	}, ImGuiCond_Once);
	ImGui::SetNextWindowSize(windowSize, ImGuiCond_Once);

	if (!ImGui::Begin("Beautify", &settings.showBeautifyPanel)) {
		ImGui::End();
		return;
	}

	// ---- Resolve selected splat node ---------------------------------
	auto selNode = editor->getSelectedNode();
	auto splatNode = std::dynamic_pointer_cast<SNSplats>(selNode);

	if (!splatNode) {
		ImGui::TextWrapped(
			"Select a Gaussian splat layer to beautify.\n\n"
			"Supported operations:\n"
			"  • Body proportion adjustment\n"
			"  • Facial structure tuning\n"
			"  • Preset golden-ratio / ideal body");
		ImGui::End();
		return;
	}

	uint32_t count = splatNode->dmng.data.count;
	ImGui::Text("Editing: %s  (%u splats)",
		splatNode->name.c_str(), count);

	ImGui::Separator();

	// ---- Target type -------------------------------------------------
	static int targetIdx = 0; // FullBody
	{
		const char* targets[] = {
			"Full Body", "Upper Body", "Lower Body",
			"Face", "Head"
		};
		if (ImGui::Combo("Target", &targetIdx, targets,
		                 IM_ARRAYSIZE(targets)))
		{
			// Re-detect segments for the new target.
			editor->beautifyParams = beautify::BeautifyController::autoDetectSegments(
				splatNode.get(),
				static_cast<beautify::TargetType>(targetIdx));
		}
	}

	// ---- Presets -----------------------------------------------------
	ImGui::Spacing();
	ImGui::Text("Presets:");
	{
		auto loadPreset = [&](const beautify::BodyPreset& preset,
		                      beautify::TargetType t) {
			targetIdx = static_cast<int>(t);
			editor->beautifyParams = beautify::BeautifyController::fromPreset(
				splatNode.get(), preset, t);
		};

		if (ImGui::Button("9-Head Body")) {
			loadPreset(beautify::presets::ideal9HeadBody(),
			           beautify::TargetType::FullBody);
		}
		ImGui::SameLine();
		if (ImGui::Button("Golden Face")) {
			loadPreset(beautify::presets::goldenFaceRatio(),
			           beautify::TargetType::Face);
		}
		ImGui::SameLine();
		if (ImGui::Button("Slim Waist")) {
			loadPreset(beautify::presets::slimWaistBody(),
			           beautify::TargetType::FullBody);
		}
		ImGui::SameLine();
		if (ImGui::Button("Auto Detect")) {
			editor->beautifyParams = beautify::BeautifyController::autoDetectSegments(
				splatNode.get(),
				static_cast<beautify::TargetType>(targetIdx));
		}
	}

	ImGui::Separator();

	// ---- Per-segment sliders -----------------------------------------
	auto& bp = editor->beautifyParams;

	if (bp.numSegments == 0) {
		ImGui::TextWrapped("No segments defined.  Click "
		                   "\"Auto Detect\" or a preset.");
	} else {
		ImGui::Text("Segment Scales  (%.2f – %.2f)",
			bp.segments[0].y_low, bp.segments[bp.numSegments-1].y_high);

		ImGui::PushItemWidth(120.0f);
		for (uint32_t k = 0; k < bp.numSegments; k++) {
			auto& seg = bp.segments[k];

			ImGui::PushID(static_cast<int>(k));

			// Label
			const char* labels[] = {
				"Feet", "Calves", "Thighs", "Torso", "Head",
				"Abdomen", "Chest",
				"Lower 1/3", "Mid 1/3", "Upper 1/3",
			};
			const char* label = (k < 10) ? labels[k] : "Segment";

			ImGui::SliderFloat(label, &seg.scale, 0.50f, 2.00f, "%.2f");
			ImGui::SameLine(180);
			// Show the absolute range for reference.
			ImGui::TextDisabled("[%.2f – %.2f]  anchor %.2f",
				seg.y_low, seg.y_high, seg.y_anchor);

			ImGui::PopID();
		}
		ImGui::PopItemWidth();
	}

	ImGui::Separator();

	// ---- Options -----------------------------------------------------
	ImGui::Checkbox("Preserve Volume", &bp.preserveVolume);
	ImGui::SameLine();
	ImGui::TextDisabled("(?)");
	if (ImGui::IsItemHovered()) {
		ImGui::SetTooltip(
			"When stretching vertically, compress X/Y "
			"inversely to keep splat volume constant.");
	}

	// ---- Axis --------------------------------------------------------
	{
		int axisIdx = static_cast<int>(bp.mainAxis);
		const char* axes[] = {"X", "Y", "Z (up)"};
		ImGui::SameLine();
		ImGui::SetNextItemWidth(80.0f);
		if (ImGui::Combo("Axis", &axisIdx, axes, 3)) {
			bp.mainAxis = static_cast<beautify::MainAxis>(axisIdx);
			// Re-detect with new axis.
			editor->beautifyParams = beautify::BeautifyController::autoDetectSegments(
				splatNode.get(),
				static_cast<beautify::TargetType>(targetIdx),
				bp.mainAxis);
		}
	}

	ImGui::Spacing();

	// ---- Action buttons ----------------------------------------------
	ImVec2 btnSize(ImGui::GetContentRegionAvail().x * 0.48f, 0);

	if (ImGui::Button("Apply", btnSize)) {
		// Snapshot before.
		auto beforeSnap = beautify::BeautifyController::createSnapshot(
			splatNode.get());
		if (beforeSnap.valid) {
			beautify::BeautifyController::applyDeformation(splatNode.get(), bp);

			auto afterSnap = beautify::BeautifyController::createSnapshot(
				splatNode.get());
			if (afterSnap.valid) {
				auto undoable =
					std::make_shared<beautify::BeautifyUndoAction>();
				undoable->pairs.push_back(
					{beforeSnap, afterSnap, splatNode.get()});
				editor->addAction(undoable);
				println("[Beautify] applied & undoable registered");
			} else {
				// Revert.
				beautify::BeautifyController::restoreSnapshot(splatNode.get(),
				                                    beforeSnap);
				beautify::BeautifyController::releaseSnapshot(beforeSnap);
				println("[Beautify] after-snapshot failed — reverted");
			}
		}
	}

	ImGui::SameLine();

	if (ImGui::Button("Preview", btnSize)) {
		// Preview without undo: snap before, apply, pop a modal to
		// ask keep/discard.  For simplicity, we just apply — the user
		// can Ctrl+Z to undo.
		editor->beautifyPreviewSnap = beautify::BeautifyController::createSnapshot(
			splatNode.get());
		if (editor->beautifyPreviewSnap.valid) {
			beautify::BeautifyController::applyDeformation(splatNode.get(), bp);
			println("[Beautify] preview applied (Ctrl+Z to revert)");
		}
	}

	if (ImGui::Button("Re-detect", btnSize)) {
		editor->beautifyParams = beautify::BeautifyController::autoDetectSegments(
			splatNode.get(),
			static_cast<beautify::TargetType>(targetIdx),
			bp.mainAxis);
	}

	ImGui::SameLine();

	if (ImGui::Button("Reset All", btnSize)) {
		for (uint32_t k = 0; k < bp.numSegments; k++) {
			bp.segments[k].scale = 1.0f;
		}
	}

	ImGui::End();
}
