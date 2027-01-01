#pragma once
#include <json.hpp>
#include <string>

namespace aui {

using Json = nlohmann::json;

/// Interactive GPU-rendered 3D viewport backed by Dear ImGui's GPU draw list
/// (works identically on OpenGL 3, Direct3D 11, Metal, and Vulkan).
/// Supports drag-to-orbit camera, scroll zoom, floor grid, XYZ axes,
/// depth-sorted shaded cubes, 3D lines, and 3D points.
void DrawViewport3D(const std::string& id, float width, float height, const Json& scene);

} // namespace aui
