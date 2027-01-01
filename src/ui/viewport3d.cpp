#include "ui/viewport3d.h"
#include "imgui.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <vector>

namespace aui {
namespace {

struct Vec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

struct OrbitCamera {
    float yaw = 0.72f;
    float pitch = 0.48f;
    float distance = 8.0f;
};

std::map<std::string, OrbitCamera> g_cameras;

ImU32 ParseHex(const std::string& hex, ImU32 fallback, float shade = 1.0f) {
    unsigned int r = 0, g = 0, b = 0, a = 255;
    if (hex.size() == 7 && hex[0] == '#') {
        if (std::sscanf(hex.c_str() + 1, "%02x%02x%02x", &r, &g, &b) != 3) return fallback;
    } else if (hex.size() == 9 && hex[0] == '#') {
        if (std::sscanf(hex.c_str() + 1, "%02x%02x%02x%02x", &r, &g, &b, &a) != 4) return fallback;
    } else {
        return fallback;
    }
    const auto clamp8 = [](float v) { return static_cast<unsigned int>(std::clamp(v, 0.0f, 255.0f)); };
    return IM_COL32(clamp8(static_cast<float>(r) * shade),
                    clamp8(static_cast<float>(g) * shade),
                    clamp8(static_cast<float>(b) * shade),
                    a);
}

struct Projected {
    ImVec2 screen{};
    float depth = 0.0f;
    bool visible = false;
};

Projected ProjectPoint(const Vec3& p, const OrbitCamera& cam, const ImVec2& center, float fovScale) {
    // Rotate around Y (yaw) then X (pitch)
    const float cy = std::cos(cam.yaw), sy = std::sin(cam.yaw);
    const float cp = std::cos(cam.pitch), sp = std::sin(cam.pitch);

    const float rx = p.x * cy - p.z * sy;
    const float rz0 = p.x * sy + p.z * cy;
    const float ry = p.y * cp - rz0 * sp;
    const float rz = p.y * sp + rz0 * cp + cam.distance;

    if (rz <= 0.1f) return {{}, rz, false};
    const float invZ = fovScale / rz;
    return {ImVec2(center.x + rx * invZ, center.y - ry * invZ), rz, true};
}

struct DrawFace {
    ImVec2 pts[4]{};
    float depth = 0.0f;
    ImU32 fill = 0;
    ImU32 edge = 0;
};

void PushCubeFaces(std::vector<DrawFace>& out,
                   const Vec3& c,
                   float size,
                   const std::string& hexColor,
                   const OrbitCamera& cam,
                   const ImVec2& center,
                   float fovScale) {
    const float h = size * 0.5f;
    const Vec3 v[8] = {
        {c.x - h, c.y - h, c.z - h}, {c.x + h, c.y - h, c.z - h},
        {c.x + h, c.y + h, c.z - h}, {c.x - h, c.y + h, c.z - h},
        {c.x - h, c.y - h, c.z + h}, {c.x + h, c.y - h, c.z + h},
        {c.x + h, c.y + h, c.z + h}, {c.x - h, c.y + h, c.z + h},
    };
    Projected proj[8];
    for (int i = 0; i < 8; ++i) proj[i] = ProjectPoint(v[i], cam, center, fovScale);

    static constexpr int kFaces[6][4] = {
        {0, 1, 2, 3}, // back
        {4, 5, 6, 7}, // front
        {0, 1, 5, 4}, // bottom
        {2, 3, 7, 6}, // top
        {0, 3, 7, 4}, // left
        {1, 2, 6, 5}, // right
    };
    static constexpr float kShades[6] = {0.72f, 0.90f, 0.58f, 1.12f, 0.80f, 0.96f};
    const ImU32 edgeCol = IM_COL32(255, 255, 255, 45);

    for (int f = 0; f < 6; ++f) {
        DrawFace face;
        bool ok = true;
        float depthSum = 0.0f;
        for (int k = 0; k < 4; ++k) {
            const Projected& pr = proj[kFaces[f][k]];
            if (!pr.visible) {
                ok = false;
                break;
            }
            face.pts[k] = pr.screen;
            depthSum += pr.depth;
        }
        if (!ok) continue;
        face.depth = depthSum * 0.25f;
        face.fill = ParseHex(hexColor, IM_COL32(59, 130, 246, 235), kShades[f]);
        face.edge = edgeCol;
        out.push_back(face);
    }
}

struct DrawTri {
    ImVec2 p0{}, p1{}, p2{};
    float depth = 0.0f;
    ImU32 fill = 0;
    ImU32 edge = 0;
};

Vec3 ReadVec3(const Json& arr, size_t offset = 0) {
    if (!arr.is_array() || arr.size() < offset + 3) return {};
    return {arr[offset].get<float>(), arr[offset + 1].get<float>(), arr[offset + 2].get<float>()};
}

} // namespace

void DrawViewport3D(const std::string& id, float width, float height, const Json& scene) {
    ImVec2 size(width <= 0.0f ? ImGui::GetContentRegionAvail().x : width, height <= 0.0f ? 260.0f : height);
    size.x = std::max(size.x, 80.0f);
    size.y = std::max(size.y, 80.0f);

    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const ImVec2 maxPos(pos.x + size.x, pos.y + size.y);
    const ImVec2 center(pos.x + size.x * 0.5f, pos.y + size.y * 0.5f);
    const float fovScale = std::min(size.x, size.y) * 0.95f;

    ImGui::InvisibleButton(("##vp3d_" + id).c_str(), size);
    const bool hovered = ImGui::IsItemHovered();
    const bool active = ImGui::IsItemActive();

    OrbitCamera& cam = g_cameras[id];
    if (active && ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
        const ImVec2 delta = ImGui::GetIO().MouseDelta;
        cam.yaw -= delta.x * 0.01f;
        cam.pitch = std::clamp(cam.pitch + delta.y * 0.01f, -1.45f, 1.45f);
    }
    if (hovered) {
        const float wheel = ImGui::GetIO().MouseWheel;
        if (wheel != 0.0f) cam.distance = std::clamp(cam.distance * (1.0f - wheel * 0.12f), 1.8f, 60.0f);
    }

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImU32 bgCol = ParseHex(scene.value("bg", "#111214"), IM_COL32(17, 18, 20, 255));
    dl->AddRectFilled(pos, maxPos, bgCol, 6.0f);
    dl->AddRect(pos, maxPos, IM_COL32(48, 50, 56, 255), 6.0f, 0, 1.0f);
    dl->PushClipRect(pos, maxPos, true);

    auto drawLine3D = [&](const Vec3& a, const Vec3& b, ImU32 col, float thickness = 1.0f) {
        const Projected pa = ProjectPoint(a, cam, center, fovScale);
        const Projected pb = ProjectPoint(b, cam, center, fovScale);
        if (pa.visible && pb.visible) dl->AddLine(pa.screen, pb.screen, col, thickness);
    };

    // Floor grid
    if (scene.value("grid", true)) {
        const ImU32 gridCol = IM_COL32(255, 255, 255, 24);
        for (int i = -4; i <= 4; ++i) {
            const float f = static_cast<float>(i);
            drawLine3D({f, 0.0f, -4.0f}, {f, 0.0f, 4.0f}, gridCol);
            drawLine3D({-4.0f, 0.0f, f}, {4.0f, 0.0f, f}, gridCol);
        }
    }

    // XYZ axes
    if (scene.value("axes", true)) {
        drawLine3D({0, 0, 0}, {2.5f, 0, 0}, IM_COL32(239, 68, 68, 220), 2.0f);
        drawLine3D({0, 0, 0}, {0, 2.5f, 0}, IM_COL32(34, 197, 94, 220), 2.0f);
        drawLine3D({0, 0, 0}, {0, 0, 2.5f}, IM_COL32(59, 130, 246, 220), 2.0f);
    }

    // Custom 3D lines
    if (scene.contains("lines") && scene["lines"].is_array()) {
        for (const Json& l : scene["lines"]) {
            if (!l.is_array() || l.size() < 6) continue;
            const std::string hex = l.size() >= 7 && l[6].is_string() ? l[6].get<std::string>() : "#38bdf8";
            drawLine3D(ReadVec3(l, 0), ReadVec3(l, 3), ParseHex(hex, IM_COL32(56, 189, 248, 255)), 1.8f);
        }
    }

    // Shaded depth-sorted cubes
    std::vector<DrawFace> faces;
    if (scene.contains("cubes") && scene["cubes"].is_array()) {
        for (const Json& cube : scene["cubes"]) {
            if (!cube.is_array() || cube.size() < 3) continue;
            const float csize = cube.size() >= 4 ? cube[3].get<float>() : 1.0f;
            const std::string hex = cube.size() >= 5 && cube[4].is_string() ? cube[4].get<std::string>() : "#3b82f6";
            PushCubeFaces(faces, ReadVec3(cube, 0), csize, hex, cam, center, fovScale);
        }
    }
    std::sort(faces.begin(), faces.end(), [](const DrawFace& a, const DrawFace& b) { return a.depth > b.depth; });
    for (const DrawFace& f : faces) {
        dl->AddQuadFilled(f.pts[0], f.pts[1], f.pts[2], f.pts[3], f.fill);
        dl->AddQuad(f.pts[0], f.pts[1], f.pts[2], f.pts[3], f.edge, 1.0f);
    }

    // Arbitrary depth-sorted 3D triangles (for custom meshes / OBJ / procedural terrain)
    if (scene.contains("triangles") && scene["triangles"].is_array()) {
        std::vector<DrawTri> tris;
        tris.reserve(scene["triangles"].size());
        for (const Json& t : scene["triangles"]) {
            if (!t.is_array() || t.size() < 9) continue;
            const Projected p0 = ProjectPoint(ReadVec3(t, 0), cam, center, fovScale);
            const Projected p1 = ProjectPoint(ReadVec3(t, 3), cam, center, fovScale);
            const Projected p2 = ProjectPoint(ReadVec3(t, 6), cam, center, fovScale);
            if (!p0.visible || !p1.visible || !p2.visible) continue;
            const std::string hex = t.size() >= 10 && t[9].is_string() ? t[9].get<std::string>() : "#38bdf8";
            tris.push_back({
                p0.screen, p1.screen, p2.screen,
                (p0.depth + p1.depth + p2.depth) / 3.0f,
                ParseHex(hex, IM_COL32(56, 189, 248, 220), 0.92f),
                IM_COL32(255, 255, 255, 36),
            });
        }
        std::sort(tris.begin(), tris.end(), [](const DrawTri& a, const DrawTri& b) { return a.depth > b.depth; });
        for (const DrawTri& t : tris) {
            dl->AddTriangleFilled(t.p0, t.p1, t.p2, t.fill);
            dl->AddTriangle(t.p0, t.p1, t.p2, t.edge, 0.8f);
        }
    }

    // 3D points
    if (scene.contains("points") && scene["points"].is_array()) {
        for (const Json& pt : scene["points"]) {
            if (!pt.is_array() || pt.size() < 3) continue;
            const float radius = pt.size() >= 4 ? pt[3].get<float>() : 4.0f;
            const std::string hex = pt.size() >= 5 && pt[4].is_string() ? pt[4].get<std::string>() : "#38bdf8";
            const Projected pr = ProjectPoint(ReadVec3(pt, 0), cam, center, fovScale);
            if (pr.visible) dl->AddCircleFilled(pr.screen, radius, ParseHex(hex, IM_COL32(56, 189, 248, 255)));
        }
    }

    dl->AddText(ImVec2(pos.x + 8.0f, pos.y + 6.0f), IM_COL32(180, 185, 195, 170), "3D · drag orbit · scroll zoom");
    dl->PopClipRect();
}

} // namespace aui
