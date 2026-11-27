
// K4A Wrapper RGBD camera control panel.
//
// Exposes device selection, stream configuration (color format / resolution /
// depth mode / FPS), multi-device wired sync (master / subordinate), IMU
// control, calibration info display, and a status readout.
//
// All SDK access goes through k4a::K4aCapture; this header pulls in only
// K4aTypes.h (no k4a.h). When SPLATSHOP_HAS_K4A is undefined
// makeK4aGUI() compiles to an empty stub.
#include "SplatEditor.h"

#ifdef SPLATSHOP_HAS_K4A
#include <algorithm>
#include "../camera/K4aCapture.h"

using std::string;
using k4a::K4aCapture;
using k4a::K4aDeviceInfo;
using k4a::K4aStreamConfig;
using k4a::K4aImuSample;
using k4a::K4aSyncMode;
using k4a::K4A_SYNC_STANDALONE;
using k4a::K4A_SYNC_MASTER;
using k4a::K4A_SYNC_SUBORDINATE;

void SplatEditor::makeK4aGUI(){

	auto editor = SplatEditor::instance;
	auto& settings = editor->settings;

	if(!settings.showK4a) return;

	ImGui::SetNextWindowSize(ImVec2(420, 580), ImGuiCond_FirstUseEver);
	if(ImGui::Begin("K4A Wrapper Camera", &settings.showK4a)){

		// Lazily create the capture object on first show.
		if(!editor->k4aCapture){
			editor->k4aCapture = std::make_shared<K4aCapture>();
		}
		auto& cap = editor->k4aCapture;

		// ==================================================================
		// Device section
		// ==================================================================
		if(ImGui::CollapsingHeader("Device", ImGuiTreeNodeFlags_DefaultOpen)){
			if(ImGui::Button("Refresh")) {
				editor->k4aDevices = K4aCapture::enumerateDevices();
				editor->k4aSelectedDevice = 0;
			}
			ImGui::SameLine();
			if(editor->k4aDevices.empty()){
				ImGui::TextDisabled("no devices");
			} else {
				auto& devs = editor->k4aDevices;
				auto cur = (editor->k4aSelectedDevice >= 0 &&
				            editor->k4aSelectedDevice < (int)devs.size())
				           ? editor->k4aSelectedDevice : 0;

				auto devLabel = [&](int i) -> string {
					auto& d = devs[i];
					return d.serialNumber.empty()
						? format("{} (#{})", d.name, d.index)
						: format("{} (SN: {})", d.name, d.serialNumber);
				};
				string previewStr = devLabel(cur);
				if(ImGui::BeginCombo("##k4adev", previewStr.c_str())){
					for(int i = 0; i < (int)devs.size(); ++i){
						bool sel = (i == cur);
						string lbl = devLabel(i);
						if(ImGui::Selectable(lbl.c_str(), sel)){
							editor->k4aSelectedDevice = i;
						}
						if(sel) ImGui::SetItemDefaultFocus();
					}
					ImGui::EndCombo();
				}

				const auto& d = devs[cur];
				ImGui::Text("Serial: %s", d.serialNumber.c_str());
				ImGui::Text("Index:  %u", d.index);
			}

			ImGui::Dummy(ImVec2(0, 4));
			bool open = cap->isOpen();
			if(ImGui::Button(open ? "Close Device" : "Open Device")){
				if(open){
					cap->close();
					editor->snK4a = nullptr;
				} else if(!editor->k4aDevices.empty()){
					int idx = std::clamp(editor->k4aSelectedDevice, 0,
					                     (int)editor->k4aDevices.size() - 1);
					cap->open((uint32_t)idx);
				}
			}

			ImGui::SameLine();
			bool streaming = cap->isStreaming();
			if(open){
				if(ImGui::Button(streaming ? "Stop" : "Start")){
					if(streaming) cap->stop();
					else          cap->start(editor->k4aStreamCfg);
				}
			} else {
				ImGui::TextDisabled("(open a device to start)");
			}
		}

		// ==================================================================
		// Stream configuration
		// ==================================================================
		if(ImGui::CollapsingHeader("Streams")){
			auto& sc = editor->k4aStreamCfg;

			// --- Color format ---
			const char* colorFormats[] = { "MJPG", "NV12", "YUY2", "BGRA32" };
			int fmtIdx = (int)sc.colorFormat;
			if (fmtIdx > 3) fmtIdx = 0;
			ImGui::Combo("Color format", &fmtIdx, colorFormats, IM_ARRAYSIZE(colorFormats));
			sc.colorFormat = (k4a_image_format_t)fmtIdx;

			// --- Color resolution ---
			const char* colorRes[] = { "OFF", "720p", "1080p", "1440p", "1536p", "2160p", "3072p" };
			int resIdx = (int)sc.colorRes;
			if (resIdx > 6) resIdx = 2;
			ImGui::Combo("Color resolution", &resIdx, colorRes, IM_ARRAYSIZE(colorRes));
			sc.colorRes = (k4a_color_resolution_t)resIdx;

			ImGui::Separator();

			// --- Depth mode ---
			const char* depthModes[] = { "OFF", "NFOV 2x2", "NFOV unbinned", "WFOV 2x2", "WFOV unbinned", "Passive IR" };
			int depthIdx = (int)sc.depthMode;
			if (depthIdx > 5) depthIdx = 2;
			ImGui::Combo("Depth mode", &depthIdx, depthModes, IM_ARRAYSIZE(depthModes));
			sc.depthMode = (k4a_depth_mode_t)depthIdx;

			// --- FPS ---
			const char* fpsOpts[] = { "5", "15", "30" };
			int fpsIdx = (int)sc.fps;
			if (fpsIdx > 2) fpsIdx = 2;
			ImGui::Combo("FPS", &fpsIdx, fpsOpts, IM_ARRAYSIZE(fpsOpts));
			sc.fps = (k4a_fps_t)fpsIdx;

			ImGui::Separator();

			ImGui::Checkbox("Synchronized images only", &sc.synchronizedImagesOnly);
			ImGui::Checkbox("Disable streaming indicator", &sc.disableStreamingIndicator);
			ImGui::InputInt("Depth delay off color (us)", &sc.depthDelayOffColorUsec);

			ImGui::Separator();

			if(ImGui::Button("Apply (restart)")){
				if(cap->isStreaming()){ cap->stop(); }
				cap->start(editor->k4aStreamCfg);
			}
		}

		// ==================================================================
		// Multi-Device Sync
		// ==================================================================
		if(ImGui::CollapsingHeader("Multi-Device Sync")){
			auto& sc = editor->k4aStreamCfg;

			const char* syncModes[] = { "Standalone", "Master", "Subordinate" };
			int syncIdx = (int)sc.syncMode;
			ImGui::Combo("Sync mode", &syncIdx, syncModes, IM_ARRAYSIZE(syncModes));
			sc.syncMode = (K4aSyncMode)syncIdx;

			if(sc.syncMode == (int)K4A_SYNC_SUBORDINATE){
				int delay = (int)sc.subordinateDelayOffMasterUsec;
				ImGui::InputInt("Subordinate delay off master (us)", &delay);
				sc.subordinateDelayOffMasterUsec = (uint32_t)std::max(0, delay);
			}

			ImGui::Separator();
			ImGui::TextDisabled("Set sync mode BEFORE starting the stream.");
			ImGui::TextDisabled("Master drives 'Sync Out'; Subordinate uses 'Sync In'.");
		}

		// ==================================================================
		// IMU
		// ==================================================================
		if(ImGui::CollapsingHeader("IMU")){
			bool imuOn = cap->isOpen() && cap->isStreaming();
			if(imuOn){
				if(ImGui::Button("Start IMU")){
					cap->startImu();
				}
				ImGui::SameLine();
				if(ImGui::Button("Stop IMU")){
					cap->stopImu();
				}

				K4aImuSample sample;
				if(cap->getImuSample(sample)){
					ImGui::Text("Accel:  X=%.2f Y=%.2f Z=%.2f (m/s^2)", sample.accX, sample.accY, sample.accZ);
					ImGui::Text("Gyro:   X=%.3f Y=%.3f Z=%.3f (rad/s)", sample.gyroX, sample.gyroY, sample.gyroZ);
					ImGui::Text("Temp:   %.1f C", sample.temperature);
				} else {
					ImGui::TextDisabled("(no IMU sample)");
				}
			} else {
				ImGui::TextDisabled("(open device and start streaming to use IMU)");
			}
		}

		// ==================================================================
		// Calibration
		// ==================================================================
		if(ImGui::CollapsingHeader("Calibration")){
			if(ImGui::Button("Show Raw Calibration")){
				editor->k4aCalibText = cap->getRawCalibration();
			}
			ImGui::SameLine();
			if(ImGui::Button("Show Parsed Calibration")){
				k4a_calibration_t cal{};
				if(cap->getCalibration(cal)){
					auto& dc = cal.depth_camera_calibration;
					auto& cc = cal.color_camera_calibration;
					editor->k4aCalibText = format(
						"Depth camera:\n"
						"  resolution: {}x{}\n"
						"  intrinsics: fx={:.2f} fy={:.2f} cx={:.2f} cy={:.2f}\n"
						"  principal:  cx={:.2f} cy={:.2f}\n"
						"  focal:      fx={:.2f} fy={:.2f}\n\n"
						"Color camera:\n"
						"  resolution: {}x{}\n"
						"  intrinsics: fx={:.2f} fy={:.2f} cx={:.2f} cy={:.2f}\n"
						"  principal:  cx={:.2f} cy={:.2f}\n"
						"  focal:      fx={:.2f} fy={:.2f}\n",
						dc.resolution_width, dc.resolution_height,
						dc.intrinsics.parameters.param.fx, dc.intrinsics.parameters.param.fy,
						dc.intrinsics.parameters.param.cx, dc.intrinsics.parameters.param.cy,
						dc.intrinsics.parameters.param.cx, dc.intrinsics.parameters.param.cy,
						dc.intrinsics.parameters.param.fx, dc.intrinsics.parameters.param.fy,
						cc.resolution_width, cc.resolution_height,
						cc.intrinsics.parameters.param.fx, cc.intrinsics.parameters.param.fy,
						cc.intrinsics.parameters.param.cx, cc.intrinsics.parameters.param.cy,
						cc.intrinsics.parameters.param.cx, cc.intrinsics.parameters.param.cy,
						cc.intrinsics.parameters.param.fx, cc.intrinsics.parameters.param.fy);
				} else {
					editor->k4aCalibText = "(calibration not available — start streaming first)";
				}
			}

			if(!editor->k4aCalibText.empty()){
				ImGui::Separator();
				// InputTextMultiline needs a char* buffer; display the text
				// in a read-only child window with a monospace font instead.
				ImGui::PushTextWrapPos(0.0f);
				ImGui::TextUnformatted(editor->k4aCalibText.c_str());
				ImGui::PopTextWrapPos();
			}
		}

		// ==================================================================
		// Status
		// ==================================================================
		if(ImGui::CollapsingHeader("Status", ImGuiTreeNodeFlags_DefaultOpen)){
			ImGui::Text("Streaming: %s", cap->isStreaming() ? "yes" : "no");
			ImGui::Text("FPS: %.1f", cap->getMeasuredFps());
			ImGui::Text("Serial: %s", cap->getSerialNumber().c_str());
			auto f = cap->getLatestFrame();
			if(f){
				ImGui::Text("Color: %dx%d (fmt %d)", f->colorWidth, f->colorHeight, (int)f->colorFormat);
				ImGui::Text("Depth: %dx%d", f->depthWidth, f->depthHeight);
				ImGui::Text("IR:    %dx%d", f->irWidth, f->irHeight);
				ImGui::Text("Frame #: %llu", (unsigned long long)f->frameIndex);
			} else {
				ImGui::TextDisabled("no frame yet");
			}
		}
	}
	ImGui::End();
}

#else // !SPLATSHOP_HAS_K4A

// Stub so drawGUI() can call this unconditionally.
void SplatEditor::makeK4aGUI() {}

#endif // SPLATSHOP_HAS_K4A
