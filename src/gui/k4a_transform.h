
// K4A Wrapper coordinate transformation + point cloud panel.
//
// Provides:
//   - Depth→Color and Color→Depth image alignment (preview the transformed
//     images as 2D textures).
//   - Depth→XYZ point cloud generation (in depth camera space).
//   - Colorized XYZRGB point cloud generation (depth aligned to color space +
//     color texture), displayed in the 3D viewport via an SNK4a scene node.
//   - PLY export of the generated point cloud.
//
// When SPLATSHOP_HAS_K4A is undefined makeK4aTransformGUI() compiles to an
// empty stub.
#include "SplatEditor.h"

#ifdef SPLATSHOP_HAS_K4A

#include "GL/glew.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>
#include <fstream>

#include "../camera/K4aCapture.h"
#include "../camera/K4aTypes.h"
#include "../scene/SNK4a.h"

using std::vector;
using k4a::K4aCapture;
using k4a::K4aFrame;

void SplatEditor::makeK4aTransformGUI() {

	auto editor = SplatEditor::instance;
	auto& settings = editor->settings;
	auto& scene = editor->scene;

	if (!settings.showK4aTransform) return;

	ImGui::SetNextWindowSize(ImVec2(500, 520), ImGuiCond_FirstUseEver);
	if (ImGui::Begin("K4A Transform / Point Cloud", &settings.showK4aTransform)) {

		auto& cap = editor->k4aCapture;
		if (!cap) {
			ImGui::TextDisabled("open the K4A control panel and connect a device first");
			ImGui::End();
			return;
		}

		// ==================================================================
		// Image transformation
		// ==================================================================
		if (ImGui::CollapsingHeader("Image Transformation")) {
			if (!cap->isStreaming()) {
				ImGui::TextDisabled("(start streaming to use transformations)");
			} else {
				// --- Depth → Color ---
				if (ImGui::Button("Depth → Color")) {
					int w = 0, h = 0;
					auto buf = cap->transformDepthToColor(w, h);
					if (buf) {
						editor->k4aTransformBuf = buf;
						editor->k4aTransformW = w;
						editor->k4aTransformH = h;
						editor->k4aTransformMode = 0; // depth-to-color
					}
				}
				ImGui::SameLine();
				// --- Color → Depth ---
				if (ImGui::Button("Color → Depth")) {
					int w = 0, h = 0;
					auto buf = cap->transformColorToDepth(w, h);
					if (buf) {
						editor->k4aTransformBuf = buf;
						editor->k4aTransformW = w;
						editor->k4aTransformH = h;
						editor->k4aTransformMode = 1; // color-to-depth
					}
				}

				// --- Display the transformed image ---
				if (editor->k4aTransformBuf) {
					ImGui::Separator();
					int w = editor->k4aTransformW, h = editor->k4aTransformH;
					int64_t pixCount = (int64_t)w * h;

					if (editor->k4aTransformMode == 0) {
						// Depth-to-color: uint16 depth, colormapped.
						if ((int64_t)editor->k4aDepthScratch.size() < pixCount * 3)
							editor->k4aDepthScratch.resize(pixCount * 3);

						if (editor->k4aDepthLUT.empty()) {
							editor->k4aDepthLUT.resize(256 * 3);
							// Inline Turbo LUT.
							for (int i = 0; i < 256; ++i) {
								float t = float(i) / 255.f;
								float r = 0.13572138f + t * (4.61539260f + t * (-42.66032258f +
									t * (132.13108234f + t * (-152.94239396f + t * 59.28637943f))));
								float g = 0.09140171f + t * (2.19418839f + t * (4.84296658f +
									t * (-14.18503333f + t * (4.27729857f + t * 2.82956604f))));
								float b = 0.10667330f + t * (12.64194608f + t * (-60.58204836f +
									t * (110.36276771f + t * (-89.99010972f + t * 27.64882782f))));
								editor->k4aDepthLUT[i*3+0] = (uint8_t)std::clamp(r * 255.f + 0.5f, 0.f, 255.f);
								editor->k4aDepthLUT[i*3+1] = (uint8_t)std::clamp(g * 255.f + 0.5f, 0.f, 255.f);
								editor->k4aDepthLUT[i*3+2] = (uint8_t)std::clamp(b * 255.f + 0.5f, 0.f, 255.f);
							}
							editor->k4aDepthLUTType = 0;
						}

						const uint16_t* depth = reinterpret_cast<const uint16_t*>(editor->k4aTransformBuf->data);
						uint8_t* d = editor->k4aDepthScratch.data();
						float maxMm = settings.k4aDepthMaxMeters * 1000.f;
						for (int64_t i = 0; i < pixCount; ++i) {
							int idx = (int)std::clamp((float)depth[i] / maxMm * 255.f, 0.f, 255.f);
							if (depth[i] == 0) idx = 0;
							d[i*3+0] = editor->k4aDepthLUT[idx*3+0];
							d[i*3+1] = editor->k4aDepthLUT[idx*3+1];
							d[i*3+2] = editor->k4aDepthLUT[idx*3+2];
						}

						if (editor->k4aTexDepth == 0 || editor->k4aTexDepthW != w || editor->k4aTexDepthH != h) {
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
						ImGui::Text("Depth→Color: %dx%d", w, h);
						float avail = ImGui::GetContentRegionAvail().x;
						ImGui::Image((ImTextureID)(void*)(intptr_t)editor->k4aTexDepth,
						             ImVec2(avail, avail * (float)h / w));
					} else {
						// Color-to-depth: BGRA32 color image.
						GLenum fmt = GL_BGRA;
						int bpp = 4;
						if (editor->k4aTexColor == 0 || editor->k4aTexColorW != w ||
						    editor->k4aTexColorH != h || editor->k4aTexColorBpp != bpp) {
							if (editor->k4aTexColor == 0) glGenTextures(1, &editor->k4aTexColor);
							glBindTexture(GL_TEXTURE_2D, editor->k4aTexColor);
							glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
							glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
							glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
							glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
							glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, fmt, GL_UNSIGNED_BYTE, nullptr);
							editor->k4aTexColorW = w; editor->k4aTexColorH = h; editor->k4aTexColorBpp = bpp;
						}
						glBindTexture(GL_TEXTURE_2D, editor->k4aTexColor);
						glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, fmt, GL_UNSIGNED_BYTE,
						                editor->k4aTransformBuf->data);
						ImGui::Text("Color→Depth: %dx%d", w, h);
						float avail = ImGui::GetContentRegionAvail().x;
						ImGui::Image((ImTextureID)(void*)(intptr_t)editor->k4aTexColor,
						             ImVec2(avail, avail * (float)h / w));
					}
				}
			}
		}

		// ==================================================================
		// Point cloud
		// ==================================================================
		if (ImGui::CollapsingHeader("Point Cloud")) {
			if (!cap->isStreaming()) {
				ImGui::TextDisabled("(start streaming to generate point clouds)");
			} else {
				ImGui::TextDisabled("Color format must be BGRA32 for colorized point clouds.");

				// --- Generate XYZ-only point cloud ---
				if (ImGui::Button("Depth → Point Cloud (XYZ)")) {
					int w = 0, h = 0;
					auto buf = cap->depthToPointCloud(w, h);
					if (buf) {
						editor->k4aPointCloudBuf = buf;
						editor->k4aPointCloudW = w;
						editor->k4aPointCloudH = h;
						editor->k4aPointCloudColorized = false;
						int64_t count = (int64_t)w * h;
						editor->k4aPointCloudCount = count;
					}
				}

				ImGui::SameLine();

				// --- Generate colorized XYZRGB point cloud ---
				if (ImGui::Button("Colorized Point Cloud")) {
					int w = 0, h = 0;
					auto buf = cap->colorizedPointCloud(w, h);
					if (buf) {
						editor->k4aPointCloudBuf = buf;
						editor->k4aPointCloudW = w;
						editor->k4aPointCloudH = h;
						editor->k4aPointCloudColorized = true;
						int64_t count = (int64_t)w * h;
						editor->k4aPointCloudCount = count;
					}
				}

				// --- Statistics ---
				if (editor->k4aPointCloudBuf) {
					ImGui::Separator();
					ImGui::Text("Points: %lld", (long long)editor->k4aPointCloudCount);
					ImGui::Text("Resolution: %dx%d", editor->k4aPointCloudW, editor->k4aPointCloudH);
					ImGui::Text("Type: %s", editor->k4aPointCloudColorized ? "XYZRGB" : "XYZ");

					// --- Show in 3D viewport ---
					bool hasNode = editor->snK4a != nullptr;
					if (ImGui::Button(hasNode ? "Hide 3D View" : "Show in 3D View")) {
						if (hasNode) {
							scene.world->remove(editor->snK4a.get());
							editor->snK4a = nullptr;
						} else if (editor->k4aPointCloudColorized) {
							editor->snK4a = std::make_shared<SNK4a>("K4A Live Cloud");
							editor->snK4a->lastFrameIndex = 0;
							scene.world->children.push_back(editor->snK4a);
							editor->snK4a->loadPointCloud(
								(const uint8_t*)editor->k4aPointCloudBuf->data,
								editor->k4aPointCloudCount);
						} else {
							ImGui::SameLine();
							ImGui::TextDisabled("(need colorized cloud for 3D display)");
						}
					}

					// --- Export PLY ---
					ImGui::Separator();
					char plyBuf[512];
					std::memset(plyBuf, 0, sizeof(plyBuf));
					std::strncpy(plyBuf, editor->k4aPlyPath.c_str(), sizeof(plyBuf) - 1);
					ImGui::SetNextItemWidth(-60);
					if (ImGui::InputText("##k4aplypath", plyBuf, sizeof(plyBuf))) {
						editor->k4aPlyPath = plyBuf;
					}
					ImGui::SameLine();
					if (ImGui::Button("Export PLY")) {
						if (editor->k4aPlyPath.empty()) {
							ImGui::SameLine();
							ImGui::TextDisabled("(enter a file path)");
						} else {
							std::ofstream ofs(editor->k4aPlyPath, std::ios::binary);
							if (ofs.is_open()) {
								int64_t n = editor->k4aPointCloudCount;
								ofs << "ply\nformat binary_little_endian 1.0\n";
								if (editor->k4aPointCloudColorized) {
									ofs << "element vertex " << n << "\n";
									ofs << "property float x\nproperty float y\nproperty float z\n";
									ofs << "property uchar red\nproperty uchar green\nproperty uchar blue\n";
									ofs << "end_header\n";
									constexpr int stride = sizeof(float) * 3 + 3;
									const uint8_t* src = (const uint8_t*)editor->k4aPointCloudBuf->data;
									for (int64_t i = 0; i < n; ++i) {
										ofs.write((const char*)(src + stride * i), stride);
									}
								} else {
									ofs << "element vertex " << n << "\n";
									ofs << "property float x\nproperty float y\nproperty float z\n";
									ofs << "end_header\n";
									const int16_t* xyz = (const int16_t*)editor->k4aPointCloudBuf->data;
									for (int64_t i = 0; i < n; ++i) {
										float p[3] = {
											xyz[i*3+0] * 0.001f,
											xyz[i*3+1] * 0.001f,
											xyz[i*3+2] * 0.001f
										};
										ofs.write((const char*)p, sizeof(p));
									}
								}
								ofs.close();
								println("K4a: exported {} points to '{}'", n, editor->k4aPlyPath);
							} else {
								println("K4a: failed to open '{}' for PLY export.", editor->k4aPlyPath);
							}
						}
					}
				}
			}
		}
	}
	ImGui::End();
}

#else // !SPLATSHOP_HAS_K4A

// Stub so drawGUI() can call this unconditionally.
void SplatEditor::makeK4aTransformGUI() {}

#endif // SPLATSHOP_HAS_K4A
