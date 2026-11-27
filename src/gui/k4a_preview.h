
// K4A Wrapper RGBD real-time preview panel.
//
// Displays the live color, depth (with colormap), and IR streams as 2D
// textures inside an ImGui window. Color format handling follows the K4A
// image formats (MJPG / BGRA32 / YUY2 / NV12). Depth and IR are uint16
// per pixel (K4A_IMAGE_FORMAT_DEPTH16 / K4A_IMAGE_FORMAT_IR16).
//
// Implementation is pure GL + ImGui: K4aFrame pixel data is uploaded to GL
// textures via glTexSubImage2D each frame and drawn with ImGui::Image. No
// external display dependency (OpenCV / Open3D) is required.
//
// When SPLATSHOP_HAS_K4A is undefined makeK4aPreviewGUI() compiles to an
// empty stub.
#include "SplatEditor.h"

#ifdef SPLATSHOP_HAS_K4A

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

// ---------------------------------------------------------------------------
// Colormap lookup tables (256 entries, RGB).
//
// These are wrapped in a named namespace `k4a_lut` to avoid collision with
// the identical anonymous-namespace symbols in orbbec_preview.h, which is
// included in the same translation unit (SplatEditor.cpp).
// ---------------------------------------------------------------------------
namespace k4a_lut {

enum ColormapType { CM_TURBO = 0, CM_JET = 1, CM_GRAY = 2, CM_INFERNO = 3 };
constexpr int CM_COUNT = 4;

void genTurboLUT(uint8_t* lut) {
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
}

void genJetLUT(uint8_t* lut) {
	for (int i = 0; i < 256; ++i) {
		float v = float(i) / 255.f;
		float r = std::clamp(1.5f - std::abs(4.f * v - 3.f), 0.f, 1.f);
		float g = std::clamp(1.5f - std::abs(4.f * v - 2.f), 0.f, 1.f);
		float b = std::clamp(1.5f - std::abs(4.f * v - 1.f), 0.f, 1.f);
		lut[i*3+0] = (uint8_t)(r * 255.f + 0.5f);
		lut[i*3+1] = (uint8_t)(g * 255.f + 0.5f);
		lut[i*3+2] = (uint8_t)(b * 255.f + 0.5f);
	}
}

void genGrayLUT(uint8_t* lut) {
	for (int i = 0; i < 256; ++i) {
		lut[i*3+0] = (uint8_t)i;
		lut[i*3+1] = (uint8_t)i;
		lut[i*3+2] = (uint8_t)i;
	}
}

void genInfernoLUT(uint8_t* lut) {
	for (int i = 0; i < 256; ++i) {
		float t = float(i) / 255.f;
		float r = std::clamp(2.0f * t, 0.f, 1.f);
		float g = std::clamp(t * t * 1.3f, 0.f, 1.f);
		float b = std::clamp(0.5f + 0.5f * std::sin(3.14159f * t), 0.f, 1.f);
		lut[i*3+0] = (uint8_t)(r * 255.f + 0.5f);
		lut[i*3+1] = (uint8_t)(g * 255.f + 0.5f);
		lut[i*3+2] = (uint8_t)(b * 255.f + 0.5f);
	}
}

void fillLUT(int type, uint8_t* lut) {
	switch (type) {
		case CM_TURBO:   genTurboLUT(lut);   break;
		case CM_JET:     genJetLUT(lut);     break;
		case CM_GRAY:    genGrayLUT(lut);    break;
		case CM_INFERNO: genInfernoLUT(lut); break;
		default:         genTurboLUT(lut);   break;
	}
}

} // namespace k4a_lut

void SplatEditor::makeK4aPreviewGUI() {

	auto editor = SplatEditor::instance;
	auto& settings = editor->settings;

	if (!settings.showK4aPreview) return;

	ImGui::SetNextWindowSize(ImVec2(680, 560), ImGuiCond_FirstUseEver);
	if (ImGui::Begin("K4A Preview", &settings.showK4aPreview)) {

		auto& cap = editor->k4aCapture;
		if (!cap) {
			ImGui::TextDisabled("open the K4A control panel and connect a device first");
			ImGui::End();
			return;
		}

		// --- Toolbar ---
		if (ImGui::Button(settings.k4aPreviewPaused ? "Resume" : "Pause")) {
			settings.k4aPreviewPaused = !settings.k4aPreviewPaused;
		}
		ImGui::SameLine();
		ImGui::Checkbox("Auto-fit", &settings.k4aPreviewAutofit);
		ImGui::SameLine();
		ImGui::SetNextItemWidth(150);
		const char* cmNames[] = { "Turbo", "Jet", "Gray", "Inferno" };
		ImGui::Combo("Depth colormap", &settings.k4aDepthColormap, cmNames, IM_ARRAYSIZE(cmNames));
		ImGui::SameLine();
		ImGui::SetNextItemWidth(100);
		ImGui::SliderFloat("Max dist (m)", &settings.k4aDepthMaxMeters, 0.5f, 20.f, "%.1f");
		ImGui::SameLine();
		ImGui::Checkbox("IR", &settings.k4aShowIr);

		ImGui::Separator();

		// --- Fetch the latest frame ---
		std::shared_ptr<K4aFrame> frame;
		if (!settings.k4aPreviewPaused) {
			frame = cap->getLatestFrame();
		}
		if (settings.k4aPreviewPaused && editor->k4aPreviewHeldFrame) {
			frame = editor->k4aPreviewHeldFrame;
		} else if (frame) {
			editor->k4aPreviewHeldFrame = frame;
		}

		if (!frame || (!frame->colorData && !frame->depthData && !frame->irData)) {
			ImGui::TextDisabled("no frame yet - start streaming from the K4A panel");
			ImGui::End();
			return;
		}

		float avail = ImGui::GetContentRegionAvail().x;
		float gap = 8.f;

		// ================================================================
		// Color image
		// ================================================================
		auto prepareColor = [](const std::shared_ptr<K4aFrame>& f,
		                       vector<uint8_t>& scratch,
		                       const uint8_t*& outData, GLenum& outGlFormat,
		                       int& outBpp, bool& outStbDecoded) -> bool {
			outData = nullptr; outGlFormat = GL_RGB; outBpp = 3; outStbDecoded = false;
			if (!f->colorData || f->colorWidth <= 0) return false;
			int fmt = (int)f->colorFormat;
			int w = f->colorWidth, h = f->colorHeight;
			const uint8_t* src = (const uint8_t*)f->colorData->data;
			int64_t pixCount = (int64_t)w * h;

			// K4A_IMAGE_FORMAT_COLOR_MJPG = 0
			if (fmt == K4A_IMAGE_FORMAT_COLOR_MJPG) {
				int dw = 0, dh = 0, dn = 0;
				uint8_t* decoded = stbi_load_from_memory(
					src, (uint32_t)f->colorData->size, &dw, &dh, &dn, 3);
				if (decoded && dw == w && dh == h) {
					outData = decoded; outGlFormat = GL_RGB; outBpp = 3; outStbDecoded = true;
				} else {
					if (decoded) stbi_image_free(decoded);
					return false;
				}
			}
			// K4A_IMAGE_FORMAT_COLOR_BGRA32 = 3
			else if (fmt == K4A_IMAGE_FORMAT_COLOR_BGRA32) {
				outData = src; outGlFormat = GL_BGRA; outBpp = 4;
			}
			// K4A_IMAGE_FORMAT_COLOR_YUY2 = 2
			else if (fmt == K4A_IMAGE_FORMAT_COLOR_YUY2) {
				if ((int64_t)scratch.size() < pixCount * 3) scratch.resize(pixCount * 3);
				uint8_t* d = scratch.data();
				for (int64_t i = 0; i < pixCount; i += 2) {
					int idx = (int)(i * 2);
					int y0 = src[idx], u = src[idx + 1] - 128;
					int y1 = src[idx + 2], v = src[idx + 3] - 128;
					d[i*3+0]   = (uint8_t)std::clamp(y0 + (int)(v * 1.402f), 0, 255);
					d[i*3+1]   = (uint8_t)std::clamp(y0 - (int)(u * 0.344f) - (int)(v * 0.714f), 0, 255);
					d[i*3+2]   = (uint8_t)std::clamp(y0 + (int)(u * 1.772f), 0, 255);
					if (i + 1 < pixCount) {
						d[(i+1)*3+0] = (uint8_t)std::clamp(y1 + (int)(v * 1.402f), 0, 255);
						d[(i+1)*3+1] = (uint8_t)std::clamp(y1 - (int)(u * 0.344f) - (int)(v * 0.714f), 0, 255);
						d[(i+1)*3+2] = (uint8_t)std::clamp(y1 + (int)(u * 1.772f), 0, 255);
					}
				}
				outData = d; outGlFormat = GL_RGB; outBpp = 3;
			}
			// K4A_IMAGE_FORMAT_COLOR_NV12 = 1
			else if (fmt == K4A_IMAGE_FORMAT_COLOR_NV12) {
				// NV12: Y plane (w*h) + interleaved UV plane (w*h/2).
				// Stride may be padded; use the reported width/height.
				if ((int64_t)scratch.size() < pixCount * 3) scratch.resize(pixCount * 3);
				uint8_t* d = scratch.data();
				const uint8_t* yPlane = src;
				const uint8_t* uvPlane = src + (int64_t)w * h;
				for (int row = 0; row < h; ++row) {
					for (int col = 0; col < w; col += 2) {
						int yIdx = row * w + col;
						int uvIdx = (row / 2) * w + col;
						int y0 = yPlane[yIdx];
						int u = uvPlane[uvIdx] - 128;
						int v = uvPlane[uvIdx + 1] - 128;
						d[yIdx*3+0] = (uint8_t)std::clamp(y0 + (int)(v * 1.402f), 0, 255);
						d[yIdx*3+1] = (uint8_t)std::clamp(y0 - (int)(u * 0.344f) - (int)(v * 0.714f), 0, 255);
						d[yIdx*3+2] = (uint8_t)std::clamp(y0 + (int)(u * 1.772f), 0, 255);
						if (col + 1 < w) {
							int y1 = yPlane[yIdx + 1];
							d[(yIdx+1)*3+0] = (uint8_t)std::clamp(y1 + (int)(v * 1.402f), 0, 255);
							d[(yIdx+1)*3+1] = (uint8_t)std::clamp(y1 - (int)(u * 0.344f) - (int)(v * 0.714f), 0, 255);
							d[(yIdx+1)*3+2] = (uint8_t)std::clamp(y1 + (int)(u * 1.772f), 0, 255);
						}
					}
				}
				outData = d; outGlFormat = GL_RGB; outBpp = 3;
			} else {
				return false;
			}
			return true;
		};

		auto drawImage = [&settings](const char* label, const uint8_t* data, int w, int h,
		                             GLenum glFormat, int bpp, float panelW,
		                             GLuint& tex, int& texW, int& texH, int& texBpp) {
			ImGui::BeginChild(label, ImVec2(panelW, 0), true);
			ImGui::Text("%s", label + 2); // skip "##" prefix
			if (!data) { ImGui::TextDisabled("no data"); ImGui::EndChild(); return; }
			if (tex == 0 || texW != w || texH != h || texBpp != bpp) {
				if (tex == 0) glGenTextures(1, &tex);
				glBindTexture(GL_TEXTURE_2D, tex);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
				glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, glFormat, GL_UNSIGNED_BYTE, nullptr);
				texW = w; texH = h; texBpp = bpp;
			}
			glBindTexture(GL_TEXTURE_2D, tex);
			glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, glFormat, GL_UNSIGNED_BYTE, data);
			float drawW = (float)w, drawH = (float)h;
			if (settings.k4aPreviewAutofit) {
				float regionW = ImGui::GetContentRegionAvail().x;
				float regionH = ImGui::GetContentRegionAvail().y - 20;
				float s = std::min(regionW / drawW, regionH / drawH);
				drawW *= s; drawH *= s;
			}
			ImGui::Image((ImTextureID)(void*)(intptr_t)tex, ImVec2(drawW, drawH));
			ImGui::Text("%dx%d  bpp=%d", w, h, bpp);
			ImGui::EndChild();
		};

		// --- Color ---
		bool showColor = frame->colorData && frame->colorWidth > 0 && frame->colorHeight > 0;
		bool showDepth = frame->depthData && frame->depthWidth > 0 && frame->depthHeight > 0;
		bool showIr    = settings.k4aShowIr && frame->irData && frame->irWidth > 0 && frame->irHeight > 0;

		// Layout: color + depth side-by-side; IR below if enabled.
		float colorW = showColor ? (avail - gap) * 0.5f : 0.f;
		float depthPanelW = showDepth ? (avail - gap) * 0.5f : 0.f;
		if (!showColor && showDepth) depthPanelW = avail;

		if (showColor) {
			const uint8_t* rawColor = nullptr;
			GLenum colorFmt = GL_RGB; int colorBpp = 3; bool stbDecoded = false;
			if (prepareColor(frame, editor->k4aColorScratch,
			                 rawColor, colorFmt, colorBpp, stbDecoded)) {
				drawImage("##K4A Color", rawColor, frame->colorWidth, frame->colorHeight,
				          colorFmt, colorBpp, colorW,
				          editor->k4aTexColor, editor->k4aTexColorW, editor->k4aTexColorH, editor->k4aTexColorBpp);
				if (stbDecoded) stbi_image_free((void*)rawColor);
			} else {
				ImGui::BeginChild("##K4A Color", ImVec2(colorW, 0), true);
				ImGui::TextDisabled("unsupported color format = %d", (int)frame->colorFormat);
				ImGui::EndChild();
			}
			ImGui::SameLine();
		}

		// --- Depth (colormapped) ---
		if (showDepth) {
			int w = frame->depthWidth, h = frame->depthHeight;
			int64_t pixCount = (int64_t)w * h;
			if ((int64_t)editor->k4aDepthScratch.size() < pixCount * 3)
				editor->k4aDepthScratch.resize(pixCount * 3);

			// Regenerate LUT if the colormap type changed.
			if (editor->k4aDepthLUTType != settings.k4aDepthColormap ||
			    editor->k4aDepthLUT.empty()) {
				editor->k4aDepthLUT.resize(256 * 3);
				k4a_lut::fillLUT(settings.k4aDepthColormap, editor->k4aDepthLUT.data());
				editor->k4aDepthLUTType = settings.k4aDepthColormap;
			}

			const uint16_t* depth = reinterpret_cast<const uint16_t*>(frame->depthData->data);
			uint8_t* d = editor->k4aDepthScratch.data();
			float maxMm = settings.k4aDepthMaxMeters * 1000.f;
			for (int64_t i = 0; i < pixCount; ++i) {
				float mm = (float)depth[i];
				int idx = (int)std::clamp(mm / maxMm * 255.f, 0.f, 255.f);
				if (depth[i] == 0) idx = 0; // invalid pixels → black
				d[i*3+0] = editor->k4aDepthLUT[idx*3+0];
				d[i*3+1] = editor->k4aDepthLUT[idx*3+1];
				d[i*3+2] = editor->k4aDepthLUT[idx*3+2];
			}

			drawImage("##K4A Depth", d, w, h, GL_RGB, 3, depthPanelW,
			          editor->k4aTexDepth, editor->k4aTexDepthW, editor->k4aTexDepthH, editor->k4aTexDepthBpp);
		}

		// --- IR (grayscale) ---
		if (showIr) {
			ImGui::Separator();
			int w = frame->irWidth, h = frame->irHeight;
			int64_t pixCount = (int64_t)w * h;
			if ((int64_t)editor->k4aIrScratch.size() < pixCount * 3)
				editor->k4aIrScratch.resize(pixCount * 3);

			const uint16_t* ir = reinterpret_cast<const uint16_t*>(frame->irData->data);
			uint8_t* d = editor->k4aIrScratch.data();
			// IR values are typically 0-1000; normalize to [0,255].
			for (int64_t i = 0; i < pixCount; ++i) {
				uint8_t v = (uint8_t)std::clamp((float)ir[i] / 4.f, 0.f, 255.f);
				d[i*3+0] = v; d[i*3+1] = v; d[i*3+2] = v;
			}

			drawImage("##K4A IR", d, w, h, GL_RGB, 3, avail,
			          editor->k4aTexIr, editor->k4aTexIrW, editor->k4aTexIrH, editor->k4aTexIrBpp);
		}

		// --- Recording indicator ---
#ifdef SPLATSHOP_HAS_K4ARECORD
		if (cap->isRecording()) {
			ImGui::Separator();
			ImGui::TextColored(ImVec4(1.0f, 0.3f, 0.3f, 1.0f), "● REC  %llu frames",
			                   (unsigned long long)cap->getRecordedFrameCount());
		}
#endif
	}
	ImGui::End();
}

#else // !SPLATSHOP_HAS_K4A

// Stub so drawGUI() can call this unconditionally.
void SplatEditor::makeK4aPreviewGUI() {}

#endif // SPLATSHOP_HAS_K4A
