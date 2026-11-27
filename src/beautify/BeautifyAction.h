#pragma once

// BeautifyAction.h — interactive beautify InputAction + undo support.
//
// Usage:
//   The user activates BeautifyAction from the menu or toolbar.
//   While active, the beautify panel is shown.  The user adjusts
//   segment sliders and clicks "Apply" to create an undoable
//   deformation.  Right-click or Esc cancels.

#include <unordered_map>
#include <memory>

#include "../actions/InputAction.h"
#include "../SplatEditor.h"
#include "BeautifyTypes.h"
#include "BeautifyController.h"

namespace beautify {

// =========================================================================
//  BeautifyUndoAction — saved snapshot, restore on undo/redo
// =========================================================================
struct BeautifyUndoAction : public Action {
	// snapshots[before]  = positions before deformation
	// snapshots[after]   = positions after deformation
	// Both are stored so that undo AND redo are O(1) device copies
	// without re-running the kernel (which could produce slightly
	// different results due to floating-point non-associativity).
	struct StatePair {
		BeautifyController::Snapshot before;
		BeautifyController::Snapshot after;
		SNSplats* node = nullptr;
	};

	std::vector<StatePair> pairs;

	~BeautifyUndoAction() {
		for (auto& p : pairs) {
			BeautifyController::releaseSnapshot(p.before);
			BeautifyController::releaseSnapshot(p.after);
		}
	}

	void undo() override {
		for (auto& p : pairs) {
			if (p.node && p.before.valid) {
				BeautifyController::restoreSnapshot(p.node, p.before);
			}
		}
	}

	void redo() override {
		for (auto& p : pairs) {
			if (p.node && p.after.valid) {
				BeautifyController::restoreSnapshot(p.node, p.after);
			}
		}
	}

	int64_t byteSize() override {
		int64_t total = 0;
		for (auto& p : pairs) {
			total += p.before.splatCount * sizeof(glm::vec3);
			total += p.after.splatCount * sizeof(glm::vec3);
		}
		return total;
	}
};

// =========================================================================
//  BeautifyAction — interactive InputAction
// =========================================================================
struct BeautifyAction : public InputAction {

	DeformationParams params;
	std::shared_ptr<BeautifyUndoAction> pendingUndo;

	// ---- Lifecycle ---------------------------------------------------

	void start() override {
		auto editor = SplatEditor::instance;
		auto node   = getSelectedSplatsNode();

		if (!node) {
			println("[BeautifyAction] start: no splats node selected");
			return;
		}

		// Default to full-body preset with auto-detected ranges.
		params = BeautifyController::autoDetectSegments(
			node, TargetType::FullBody, MainAxis::Z);

		println("[BeautifyAction] started with {} segments",
		        params.numSegments);
	}

	void update() override {
		// Nothing continuous happens — the user clicks "Apply" in the
		// GUI panel to commit a deformation.  This method exists for
		// symmetry with the InputAction interface.
	}

	void stop() override {
		// Finalise any pending undoable.
		if (pendingUndo && !pendingUndo->pairs.empty()) {
			SplatEditor::instance->addAction(pendingUndo);
		}
		pendingUndo.reset();
		println("[BeautifyAction] stopped");
	}

	void makeToolbarSettings() override {
		// Delegated to the beautify GUI panel (gui/beautify.h).
		// The panel reads this->params and writes back.
	}

	// ---- Helpers -----------------------------------------------------

	/// Return the currently selected SNSplats node, or nullptr.
	static SNSplats* getSelectedSplatsNode() {
		auto sel = SplatEditor::instance->getSelectedNode();
		return dynamic_cast<SNSplats*>(sel.get());
	}

	/// Take a "before" snapshot, apply deformation, take "after"
	/// snapshot, and push to the undo stack.
	void commitDeformation() {
		auto editor = SplatEditor::instance;
		auto node   = getSelectedSplatsNode();
		if (!node || node->dmng.data.count == 0) {
			println("[BeautifyAction] commitDeformation: no valid node");
			return;
		}

		// Snapshot before.
		auto beforeSnap = BeautifyController::createSnapshot(node);
		if (!beforeSnap.valid) {
			println("[BeautifyAction] commitDeformation: snapshot failed");
			return;
		}

		// Apply.
		BeautifyController::applyDeformation(node, params);

		// Snapshot after.
		auto afterSnap = BeautifyController::createSnapshot(node);
		if (!afterSnap.valid) {
			// Restore before and bail out.
			BeautifyController::restoreSnapshot(node, beforeSnap);
			BeautifyController::releaseSnapshot(beforeSnap);
			println("[BeautifyAction] commitDeformation: after-snapshot failed — reverted");
			return;
		}

		// Build undoable.
		auto undoable = std::make_shared<BeautifyUndoAction>();
		undoable->pairs.push_back({beforeSnap, afterSnap, node});
		editor->addAction(undoable);

		println("[BeautifyAction] deformation committed");
	}

	/// Preview the current params without creating an undo entry.
	/// The caller should snapshot first and restore on cancel.
	void previewDeformation() {
		auto node = getSelectedSplatsNode();
		if (!node) return;
		BeautifyController::applyDeformation(node, params);
	}
};

} // namespace beautify
