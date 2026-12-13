// RGBA pictures as GL textures for ImGui::Image (face previews). UI thread only.
#pragma once
#include <cstdint>

#include "imgui.h"

namespace ll {
ImTextureID MakeTexture(const uint8_t* rgba, int w, int h);  // 0 on failure
void FreeTexture(ImTextureID t);
}  // namespace ll
