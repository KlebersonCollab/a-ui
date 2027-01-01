#pragma once
#include <json.hpp>
#include <string>

namespace aui {

using Json = nlohmann::json;

/// Interactive GPU-rendered 3D viewport backed by Dear ImGui's GPU draw list
/// (works identically on OpenGL 3, Direct3D 11, Metal, and Vulkan).
/// Supports orbit/pan/zoom camera, presets, wireframe, directional shading,
/// cubes, spheres, cylinders, cones, planes, arbitrary triangles, lines, points,
/// 3D text labels, and click/hover object picking.
Json DrawViewport3D(const std::string& id, float width, float height, const Json& scene);

} // namespace aui
