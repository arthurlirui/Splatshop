
// K4A Wrapper MKV recording / playback panel.
//
// Recording: configures a .mkv output file and writes captures from the live
// stream (depth / color / IR / IMU) using the k4arecord API. The recording is
// started/stopped from this panel while the device is streaming.
//
// Playback: opens an existing .mkv recording, reads captures sequentially,
// and displays the current frame (color + depth) as 2D textures. A progress
// bar and seek control allow navigation.
//
// When SPLATSHOP_HAS_K4A or SPLATSHOP_HAS_K4ARECORD is undefined,
// makeK4aRecordGUI() compiles to an empty stub.
#include "SplatEditor.h"

#if defined(SPLATSHOP_HAS_K4A) && defined(SPLATSHOP_HAS_K4ARECORD)

#include "GL/glew.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

#include "stb/stb_image.h"

#include "../camera/K4aCapture.h"
#include "../camera/K4aTypes.h"

using std::vector;
using k4a::K4aCapture;
using k4a::K4aFrame;
using k4a::K4aRecordConfig;

void SplatEditor::makeK4aRecordGUI() {

	auto editor = SplatEditor::instance;
	auto& settings = editor->settings;

	if (!settings.showK4aRecord) return;

	ImGui::SetNextWindowSize(ImVec2(560, 520), ImGuiCond_FirstUseEver);
	if (ImGui::Begin("K4A Record / Playback", &settings.showK4aRecord)) {

		auto& cap = editor->k4aCapture;
		if (!cap) {
			ImGui::TextDisabled("open the K4A control panel and connect a device first");
			ImGui::End();
			return;
		}

		// ==================================================================
		// Recording section
		// ==================================================================
		if (ImGui::CollapsingHeader("Recording", ImGuiTreeNodeFlags_DefaultOpen)) {
			// File path.
			char pathBuf[512];
			std::memset(pathBuf, 0, sizeof(pathBuf));
			std::strncpy(pathBuf, editor->k4aRecordPath.c_str(), sizeof(pathBuf) - 1);
			ImGui::SetNextItemWidth(-80);
			if (ImGui::InputText("##k4arecpath", pathBuf, sizeof(pathBuf))) {
				editor->k4aRecordPath = pathBuf;
			}
			ImGui::SameLine();
			if (ImGui::Button("Browse...")) {
				// Simple file dialog: open a native dialog would require a
				// dependency; we use ImGui's InputText for now and let the
				// user paste/type the path. This button is a placeholder.
				ImGui::OpenPopup("##k4arecbrowse");
			}

			ImGui::Separator();

			// Recording options.
			ImGui::Checkbox("Record IMU", &editor->k4aRecordCfg.recordImu);
			ImGui::SameLine();
			ImGui::TextDisabled("(color/depth/IR are always recorded from the active stream config)");

			ImGui::Separator();

			// Start / Stop.
			bool recording = cap->isRecording();
			bool canRecord = cap->isOpen() && cap->isStreaming() && !editor->k4aRecordPath.empty();

			if (recording) {
				if (ImGui::Button("Stop Recording")) {
					cap->stopRecording();
				}
				ImGui::SameLine();
				ImGui::TextColored(ImVec4(1.0f, 0.3f, 0.3f, 1.0f), "● REC  %llu frames",
				                   (unsigned long long)cap->getRecordedFrameCount());
			} else {
				if (ImGui::Button("Start Recording")) {
					if (!canRecord) {
						ImGui::SameLine();
						ImGui::TextDisabled("(need: device open, streaming, and a file path)");
					} else {
						K4aRecordConfig cfg;
						cfg.filePath = editor->k4aRecordPath;
						cfg.recordImu = editor->k4aRecordCfg.recordImu;
						cap->getStreamConfig(cfg.streamCfg);
						cap->startRecording(cfg);
					}
				}
				if (!canRecord) {
					ImGui::SameLine();
					ImGui::TextDisabled("(need: device open, streaming, and a file path)");
				}
			}
		}

		// ==================================================================
		// Playback section
		// ==================================================================
		if (ImGui::CollapsingHeader("Playback")) {
			// File path.
			char pbBuf[512];
			std::memset(pbBuf, 0, sizeof(pbBuf));
			std::strncpy(pbBuf, editor->k4aPlaybackPath.c_str(), sizeof(pbBuf) - 1);
			ImGui::SetNextItemWidth(-80);
			if (ImGui::InputText("##k4apbpath", pbBuf, sizeof(pbBuf))) {
				editor->k4aPlaybackPath = pbBuf;
			}
			ImGui::SameLine();
			if (ImGui::Button("Browse##2")) {
				// Placeholder — same as recording.
			}

			ImGui::Separator();

			bool pbOpen = cap->isOpenPlayback();

			if (ImGui::Button(pbOpen ? "Close Playback" : "Open Playback")) {
				if (pbOpen) {
					cap->closePlayback();
					editor->k4aPlaybackFrame.reset();
				} else if (!editor->k4aPlaybackPath.empty()) {
					if (cap->openPlayback(editor->k4aPlaybackPath)) {
						editor->k4aPlaybackPlaying = false;
						editor->k4aPlaybackPos = 0;
					}
				}
			}

			if (pbOpen) {
				int64_t length = cap->playbackGetLength();
				ImGui::Text("Duration: %.3f s", length / 1e6);

				ImGui::Separator();

				// Play / Pause / Next / Prev controls.
				if (ImGui::Button(editor->k4aPlaybackPlaying ? "Pause" : "Play")) {
					editor->k4aPlaybackPlaying = !editor->k4aPlaybackPlaying;
				}
				ImGui::SameLine();
				if (ImGui::Button("Next Frame")) {
					std::shared_ptr<K4aFrame> f;
					if (cap->playbackGetNextCapture(f)) {
						editor->k4aPlaybackFrame = f;
					}
				}

				// Progress bar / seek slider.
				int64_t pos = editor->k4aPlaybackPos;
				float frac = length > 0 ? (float)((double)pos / (double)length) : 0.f;
				frac = std::clamp(frac, 0.f, 1.f);
				ImGui::ProgressBar(frac, ImVec2(-1, 0));
				ImGui::Text("Position: %.3f s / %.3f s", pos / 1e6, length / 1e6);

				// Auto-play: read next frame each tick when playing.
				if (editor->k4aPlaybackPlaying) {
					std::shared_ptr<K4aFrame> f;
					if (cap->playbackGetNextCapture(f)) {
						editor->k4aPlaybackFrame = f;
						// Approximate position from the frame timestamp.
						editor->k4aPlaybackPos = (int64_t)f->timestampUs;
					} else {
						// EOF — stop playing.
						editor->k4aPlaybackPlaying = false;
					}
				}

				// --- Display the current playback frame ---
				auto& f = editor->k4aPlaybackFrame;
				if (f) {
					ImGui::Separator();
					float avail = ImGui::GetContentRegionAvail().x;

					// Color (decode MJPG if needed).
					if (f->colorData && f->colorWidth > 0) {
						const uint8_t* colorPtr = nullptr;
						bool stbDecoded = false;
						int colorBpp = 3;
						GLenum colorFmt = GL_RGB;

						if ((int)f->colorFormat == K4A_IMAGE_FORMAT_COLOR_BGRA32) {
							colorPtr = (const uint8_t*)f->colorData->data;
							colorFmt = GL_BGRA; colorBpp = 4;
						} else if ((int)f->colorFormat == K4A_IMAGE_FORMAT_COLOR_MJPG) {
							int dw = 0, dh = 0, dn = 0;
							uint8_t* decoded = stbi_load_from_memory(
								(const uint8_t*)f->colorData->data, (int)f->colorData->size,
								&dw, &dh, &dn, 3);
							if (decoded && dw == f->colorWidth && dh == f->colorHeight) {
								colorPtr = decoded;
								stbDecoded = true;
							} else {
								if (decoded) stbi_image_free(decoded);
							}
						}

						if (colorPtr) {
							int w = f->colorWidth, h = f->colorHeight;
							if (editor->k4aTexColor == 0 || editor->k4aTexColorW != w ||
							    editor->k4aTexColorH != h || editor->k4aTexColorBpp != colorBpp) {
								if (editor->k4aTexColor == 0) glGenTextures(1, &editor->k4aTexColor);
								glBindTexture(GL_TEXTURE_2D, editor->k4aTexColor);
								glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
								glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
								glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
								glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
								glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, colorFmt, GL_UNSIGNED_BYTE, nullptr);
								editor->k4aTexColorW = w; editor->k4aTexColorH = h; editor->k4aTexColorBpp = colorBpp;
							}
							glBindTexture(GL_TEXTURE_2D, editor->k4aTexColor);
							glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, f->colorWidth, f->colorHeight,
							                colorFmt, GL_UNSIGNED_BYTE, colorPtr);
							ImGui::Text("Color: %dx%d", f->colorWidth, f->colorHeight);
							ImGui::Image((ImTextureID)(void*)(intptr_t)editor->k4aTexColor,
							             ImVec2(avail, avail * (float)f->colorHeight / f->colorWidth));
							if (stbDecoded) stbi_image_free((void*)colorPtr);
						} else {
							ImGui::TextDisabled("failed to decode color (fmt=%d)", (int)f->colorFormat);
						}
					}

					// Depth.
					if (f->depthData && f->depthWidth > 0) {
						int w = f->depthWidth, h = f->depthHeight;
						int64_t pixCount = (int64_t)w * h;
						if ((int64_t)editor->k4aDepthScratch.size() < pixCount * 3)
							editor->k4aDepthScratch.resize(pixCount * 3);

						if (editor->k4aDepthLUTType != settings.k4aDepthColormap ||
						    editor->k4aDepthLUT.empty()) {
							editor->k4aDepthLUT.resize(256 * 3);
							// Inline Turbo LUT (same as the preview panel's generator;
							// we can't import it from k4a_preview.h's anonymous namespace).
							auto& lut = editor->k4aDepthLUT;
							for (int i = 0; i < 256; ++i) {
								float t = float(i) / 255.f;
								float r = 0.13572138f + t * (4.61539260f + t * (-42.66032258f +
									t * (132.13108234f + t * (-152.94239396f + t * 59.28637943f))));
								float g = 0.09140171f + t * (2.19418839f + t * (4.84296658f +
									t * (-14.18503333f + t * (4.27729857f + t * 2.82956604f))));
								float b = 0.10667330f + t * (12.64194608f + t * (-60.58204836f +
									t * (110.36276771f + t * (-89.99010972f + t * 27.64882782f))));
								lut[i*3+0] = (uint8_t)std::clamp(r * 255.f + 0.5f, 0.f, 255.f);
								lut[i*3+1] = (uint8_t)std::clamp(g * 255.f + 0.5f, 0.f, 255.f);
								lut[i*3+2] = (uint8_t)std::clamp(b * 255.f + 0.5f, 0.f, 255.f);
							}
							editor->k4aDepthLUTType = settings.k4aDepthColormap;
						}

						const uint16_t* depth = reinterpret_cast<const uint16_t*>(f->depthData->data);
						uint8_t* d = editor->k4aDepthScratch.data();
						float maxMm = settings.k4aDepthMaxMeters * 1000.f;
						for (int64_t i = 0; i < pixCount; ++i) {
							int idx = (int)std::clamp((float)depth[i] / maxMm * 255.f, 0.f, 255.f);
							if (depth[i] == 0) idx = 0;
							d[i*3+0] = editor->k4aDepthLUT[idx*3+0];
							d[i*3+1] = editor->k4aDepthLUT[idx*3+1];
							d[i*3+2] = editor->k4aDepthLUT[idx*3+2];
						}

						if (editor->k4aTexDepth == 0 || editor->k4aTexDepthW != w ||
						    editor->k4aTexDepthH != h) {
							if (editor->k4aTexDepth == 0) glGenTextures(1, &editor->k4aTexDepth);
							glBindTexture(GL_TEXTURE_2D, editor->k4aTexDepth);
							glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
							glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
							glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
							glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
							glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGB, GL_UNSIGNED_BYTE, nullptr);
							editor->k4aTexDepthW = w; editor->k4aTexDepthH = h; editor->k4aTexDepthBpp = 3;
						}
						glBindTexture(GL_TEXTURE_2D, editor->k4aTexDepth);
						glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGB, GL_UNSIGNED_BYTE, d);
						ImGui::Text("Depth: %dx%d", w, h);
						ImGui::Image((ImTextureID)(void*)(intptr_t)editor->k4aTexDepth,
						             ImVec2(avail, avail * (float)h / w));
					}
				} else {
					ImGui::TextDisabled("(no frame — press Play or Next Frame)");
				}
			}
		}
	}
	ImGui::End();
}

#else // !SPLATSHOP_HAS_K4A || !SPLATSHOP_HAS_K4ARECORD

// Stub so drawGUI() can call this unconditionally.
void SplatEditor::makeK4aRecordGUI() {}

#endif // SPLATSHOP_HAS_K4A && SPLATSHOP_HAS_K4ARECORD
