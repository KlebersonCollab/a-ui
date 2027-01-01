#include "ui/viewport3d.h"
#include "platform/gpu.h"
#include "imgui.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <vector>

namespace aui {
namespace {

constexpr float kPi = 3.14159265358979323846f;

struct Vec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

Vec3 operator+(const Vec3& a, const Vec3& b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3 operator-(const Vec3& a, const Vec3& b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 operator*(const Vec3& a, float s) { return {a.x * s, a.y * s, a.z * s}; }

Vec3 Cross(const Vec3& a, const Vec3& b) {
    return {
        a.y * b.z - a.z * b.y,
        a.z * b.x - a.x * b.z,
        a.x * b.y - a.y * b.x,
    };
}

float Dot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

Vec3 Normalize(const Vec3& v) {
    const float len = std::sqrt(Dot(v, v));
    if (len <= 1e-6f) return {0.0f, 1.0f, 0.0f};
    return v * (1.0f / len);
}

struct OrbitCamera {
    float yaw = 0.72f;
    float pitch = 0.48f;
    float distance = 8.0f;
    float fov = 0.95f;
    Vec3 target{};
    std::string lastPreset;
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

Projected ProjectPoint(const Vec3& worldP, const OrbitCamera& cam, const ImVec2& center, float fovScale) {
    const Vec3 p = worldP - cam.target;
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

void ParseHexFloat(const std::string& hex, float out[4], float fr = 0.23f, float fg = 0.51f, float fb = 0.96f, float fa = 1.0f) {
    unsigned int r = 0, g = 0, b = 0, a = 255;
    if (hex.size() == 7 && hex[0] == '#' && std::sscanf(hex.c_str() + 1, "%02x%02x%02x", &r, &g, &b) == 3) {
        out[0] = static_cast<float>(r) / 255.0f;
        out[1] = static_cast<float>(g) / 255.0f;
        out[2] = static_cast<float>(b) / 255.0f;
        out[3] = 1.0f;
    } else if (hex.size() == 9 && hex[0] == '#' && std::sscanf(hex.c_str() + 1, "%02x%02x%02x%02x", &r, &g, &b, &a) == 4) {
        out[0] = static_cast<float>(r) / 255.0f;
        out[1] = static_cast<float>(g) / 255.0f;
        out[2] = static_cast<float>(b) / 255.0f;
        out[3] = static_cast<float>(a) / 255.0f;
    } else {
        out[0] = fr; out[1] = fg; out[2] = fb; out[3] = fa;
    }
}

void BuildMvpMatrix(const OrbitCamera& cam, float width, float height, float mvp[16]) {
    // Matches ProjectPoint exactly:
    //   p = world - target
    //   rx = p.x * cy - p.z * sy
    //   rz0 = p.x * sy + p.z * cy
    //   ry = p.y * cp - rz0 * sp
    //   rz = p.y * sp + rz0 * cp + distance
    //   screenX = centerX + rx * (fovScale / rz)  =>  ndcX = rx * (2*fovScale/width) / rz
    //   screenY = centerY - ry * (fovScale / rz)  =>  ndcY = ry * (2*fovScale/height) / rz
    const float fovScale = std::min(width, height) * cam.fov;
    const float sx = (2.0f * fovScale) / std::max(width, 1.0f);
    const float sy = (2.0f * fovScale) / std::max(height, 1.0f);
    const float cy = std::cos(cam.yaw), s_y = std::sin(cam.yaw);
    const float cp = std::cos(cam.pitch), sp = std::sin(cam.pitch);
    const float zNear = 0.1f;
    const float zFar = 200.0f;
    const float A = (zFar + zNear) / (zFar - zNear);
    const float B = -(2.0f * zFar * zNear) / (zFar - zNear);

    // Row-vector view transform applied to (world - target):
    // rx  =  cy*x + 0*y  - s_y*z
    // ry  = -sp*s_y*x + cp*y - sp*cy*z
    // rz  =  cp*s_y*x + sp*y + cp*cy*z + distance
    const Vec3 t = cam.target;
    const float tx = -(cy * t.x - s_y * t.z);
    const float ty = -(-sp * s_y * t.x + cp * t.y - sp * cy * t.z);
    const float tz = -(cp * s_y * t.x + sp * t.y + cp * cy * t.z) + cam.distance;

    // Column-major OpenGL matrix m[col*4 + row]
    // col 0 (x)
    mvp[0] = sx * cy;
    mvp[1] = sy * (-sp * s_y);
    mvp[2] = A * (cp * s_y);
    mvp[3] = cp * s_y;
    // col 1 (y)
    mvp[4] = 0.0f;
    mvp[5] = sy * cp;
    mvp[6] = A * sp;
    mvp[7] = sp;
    // col 2 (z)
    mvp[8] = sx * (-s_y);
    mvp[9] = sy * (-sp * cy);
    mvp[10] = A * (cp * cy);
    mvp[11] = cp * cy;
    // col 3 (w / translation)
    mvp[12] = sx * tx;
    mvp[13] = sy * ty;
    mvp[14] = A * tz + B;
    mvp[15] = tz;
}

struct DrawPoly {
    Vec3 w[4]{};
    ImVec2 pts[4]{};
    int count = 3;
    float depth = 0.0f;
    Vec3 normal{0.0f, 1.0f, 0.0f};
    float rgba[4]{0.23f, 0.51f, 0.96f, 1.0f};
    ImU32 fill = 0;
    ImU32 edge = 0;
    bool wireframe = false;
};

struct PickableItem {
    std::string id;
    ImVec2 screen{};
    float radiusPx = 12.0f;
    float depth = 0.0f;
};

const Vec3 kLightDir = Normalize({0.45f, 0.80f, 0.55f});

float ShadeFromNormal(const Vec3& n) {
    const float ndl = std::abs(Dot(Normalize(n), kLightDir));
    return 0.42f + 0.68f * ndl;
}

Vec3 ReadVec3(const Json& arr, size_t offset = 0) {
    if (!arr.is_array() || arr.size() < offset + 3) return {};
    return {arr[offset].get<float>(), arr[offset + 1].get<float>(), arr[offset + 2].get<float>()};
}

void PushTri(std::vector<DrawPoly>& out,
             const Vec3& a, const Vec3& b, const Vec3& c,
             const std::string& hexColor,
             ImU32 fallback,
             bool wireframe,
             const OrbitCamera& cam,
             const ImVec2& center,
             float fovScale) {
    const Projected pa = ProjectPoint(a, cam, center, fovScale);
    const Projected pb = ProjectPoint(b, cam, center, fovScale);
    const Projected pc = ProjectPoint(c, cam, center, fovScale);
    if (!pa.visible || !pb.visible || !pc.visible) return;
    const Vec3 normal = Cross(b - a, c - a);
    const float shade = ShadeFromNormal(normal);
    DrawPoly poly;
    poly.count = 3;
    poly.w[0] = a; poly.w[1] = b; poly.w[2] = c;
    poly.normal = normal;
    ParseHexFloat(hexColor, poly.rgba, 0.22f, 0.74f, 0.97f, 0.92f);
    poly.pts[0] = pa.screen;
    poly.pts[1] = pb.screen;
    poly.pts[2] = pc.screen;
    poly.depth = (pa.depth + pb.depth + pc.depth) / 3.0f;
    poly.fill = ParseHex(hexColor, fallback, shade);
    poly.edge = wireframe ? poly.fill : IM_COL32(255, 255, 255, 34);
    poly.wireframe = wireframe;
    out.push_back(poly);
}

void PushQuad(std::vector<DrawPoly>& out,
              const Vec3& a, const Vec3& b, const Vec3& c, const Vec3& d,
              const std::string& hexColor,
              ImU32 fallback,
              bool wireframe,
              const OrbitCamera& cam,
              const ImVec2& center,
              float fovScale) {
    const Projected pa = ProjectPoint(a, cam, center, fovScale);
    const Projected pb = ProjectPoint(b, cam, center, fovScale);
    const Projected pc = ProjectPoint(c, cam, center, fovScale);
    const Projected pd = ProjectPoint(d, cam, center, fovScale);
    if (!pa.visible || !pb.visible || !pc.visible || !pd.visible) return;
    const Vec3 normal = Cross(b - a, c - a);
    const float shade = ShadeFromNormal(normal);
    DrawPoly poly;
    poly.count = 4;
    poly.w[0] = a; poly.w[1] = b; poly.w[2] = c; poly.w[3] = d;
    poly.normal = normal;
    ParseHexFloat(hexColor, poly.rgba, 0.23f, 0.51f, 0.96f, 0.92f);
    poly.pts[0] = pa.screen;
    poly.pts[1] = pb.screen;
    poly.pts[2] = pc.screen;
    poly.pts[3] = pd.screen;
    poly.depth = (pa.depth + pb.depth + pc.depth + pd.depth) * 0.25f;
    poly.fill = ParseHex(hexColor, fallback, shade);
    poly.edge = wireframe ? poly.fill : IM_COL32(255, 255, 255, 42);
    poly.wireframe = wireframe;
    out.push_back(poly);
}

void PushCube(std::vector<DrawPoly>& out, const Vec3& c, float size, const std::string& hexColor,
              bool wireframe, const OrbitCamera& cam, const ImVec2& center, float fovScale) {
    const float h = size * 0.5f;
    const Vec3 v[8] = {
        {c.x - h, c.y - h, c.z - h}, {c.x + h, c.y - h, c.z - h},
        {c.x + h, c.y + h, c.z - h}, {c.x - h, c.y + h, c.z - h},
        {c.x - h, c.y - h, c.z + h}, {c.x + h, c.y - h, c.z + h},
        {c.x + h, c.y + h, c.z + h}, {c.x - h, c.y + h, c.z + h},
    };
    const ImU32 fb = IM_COL32(59, 130, 246, 235);
    PushQuad(out, v[0], v[1], v[2], v[3], hexColor, fb, wireframe, cam, center, fovScale);
    PushQuad(out, v[4], v[5], v[6], v[7], hexColor, fb, wireframe, cam, center, fovScale);
    PushQuad(out, v[0], v[1], v[5], v[4], hexColor, fb, wireframe, cam, center, fovScale);
    PushQuad(out, v[2], v[3], v[7], v[6], hexColor, fb, wireframe, cam, center, fovScale);
    PushQuad(out, v[0], v[3], v[7], v[4], hexColor, fb, wireframe, cam, center, fovScale);
    PushQuad(out, v[1], v[2], v[6], v[5], hexColor, fb, wireframe, cam, center, fovScale);
}

void PushSphere(std::vector<DrawPoly>& out, const Vec3& c, float radius, int segs,
                const std::string& hexColor, bool wireframe, const OrbitCamera& cam, const ImVec2& center, float fovScale) {
    const int stacks = std::clamp(segs / 2, 4, 16);
    const int slices = std::clamp(segs, 6, 24);
    const ImU32 fb = IM_COL32(56, 189, 248, 235);
    for (int i = 0; i < stacks; ++i) {
        const float phi0 = kPi * (static_cast<float>(i) / static_cast<float>(stacks) - 0.5f);
        const float phi1 = kPi * (static_cast<float>(i + 1) / static_cast<float>(stacks) - 0.5f);
        for (int j = 0; j < slices; ++j) {
            const float th0 = 2.0f * kPi * (static_cast<float>(j) / static_cast<float>(slices));
            const float th1 = 2.0f * kPi * (static_cast<float>(j + 1) / static_cast<float>(slices));
            auto pt = [&](float phi, float th) -> Vec3 {
                const float cp = std::cos(phi);
                return {c.x + radius * cp * std::cos(th), c.y + radius * std::sin(phi), c.z + radius * cp * std::sin(th)};
            };
            PushQuad(out, pt(phi0, th0), pt(phi0, th1), pt(phi1, th1), pt(phi1, th0), hexColor, fb, wireframe, cam, center, fovScale);
        }
    }
}

void PushCylinder(std::vector<DrawPoly>& out, const Vec3& c, float radius, float height, int segs,
                  const std::string& hexColor, bool wireframe, const OrbitCamera& cam, const ImVec2& center, float fovScale) {
    const int slices = std::clamp(segs, 6, 28);
    const float h2 = height * 0.5f;
    const Vec3 botCenter{c.x, c.y - h2, c.z};
    const Vec3 topCenter{c.x, c.y + h2, c.z};
    const ImU32 fb = IM_COL32(168, 85, 247, 235);
    for (int i = 0; i < slices; ++i) {
        const float a0 = 2.0f * kPi * (static_cast<float>(i) / static_cast<float>(slices));
        const float a1 = 2.0f * kPi * (static_cast<float>(i + 1) / static_cast<float>(slices));
        const Vec3 b0{c.x + radius * std::cos(a0), c.y - h2, c.z + radius * std::sin(a0)};
        const Vec3 b1{c.x + radius * std::cos(a1), c.y - h2, c.z + radius * std::sin(a1)};
        const Vec3 t0{b0.x, c.y + h2, b0.z};
        const Vec3 t1{b1.x, c.y + h2, b1.z};
        PushQuad(out, b0, b1, t1, t0, hexColor, fb, wireframe, cam, center, fovScale);
        PushTri(out, topCenter, t0, t1, hexColor, fb, wireframe, cam, center, fovScale);
        PushTri(out, botCenter, b1, b0, hexColor, fb, wireframe, cam, center, fovScale);
    }
}

void PushCone(std::vector<DrawPoly>& out, const Vec3& c, float radius, float height, int segs,
              const std::string& hexColor, bool wireframe, const OrbitCamera& cam, const ImVec2& center, float fovScale) {
    const int slices = std::clamp(segs, 6, 28);
    const float h2 = height * 0.5f;
    const Vec3 botCenter{c.x, c.y - h2, c.z};
    const Vec3 apex{c.x, c.y + h2, c.z};
    const ImU32 fb = IM_COL32(251, 146, 60, 235);
    for (int i = 0; i < slices; ++i) {
        const float a0 = 2.0f * kPi * (static_cast<float>(i) / static_cast<float>(slices));
        const float a1 = 2.0f * kPi * (static_cast<float>(i + 1) / static_cast<float>(slices));
        const Vec3 b0{c.x + radius * std::cos(a0), c.y - h2, c.z + radius * std::sin(a0)};
        const Vec3 b1{c.x + radius * std::cos(a1), c.y - h2, c.z + radius * std::sin(a1)};
        PushTri(out, b0, b1, apex, hexColor, fb, wireframe, cam, center, fovScale);
        PushTri(out, botCenter, b1, b0, hexColor, fb, wireframe, cam, center, fovScale);
    }
}

void ApplyPreset(OrbitCamera& cam, const std::string& preset) {
    if (preset == "top") { cam.yaw = 0.0f; cam.pitch = 1.45f; }
    else if (preset == "front") { cam.yaw = 0.0f; cam.pitch = 0.0f; }
    else if (preset == "right") { cam.yaw = kPi * 0.5f; cam.pitch = 0.0f; }
    else if (preset == "left") { cam.yaw = -kPi * 0.5f; cam.pitch = 0.0f; }
    else if (preset == "iso") { cam.yaw = 0.72f; cam.pitch = 0.48f; }
    else if (preset == "reset") { cam.yaw = 0.72f; cam.pitch = 0.48f; cam.distance = 8.0f; cam.target = {}; }
}

} // namespace

Json DrawViewport3D(const std::string& id, float width, float height, const Json& scene) {
    ImVec2 size(width <= 0.0f ? ImGui::GetContentRegionAvail().x : width, height <= 0.0f ? 260.0f : height);
    size.x = std::max(size.x, 80.0f);
    size.y = std::max(size.y, 80.0f);

    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const ImVec2 maxPos(pos.x + size.x, pos.y + size.y);
    const ImVec2 center(pos.x + size.x * 0.5f, pos.y + size.y * 0.5f);

    OrbitCamera& cam = g_cameras[id];

    // Apply Python-controlled camera overrides if provided.
    if (scene.contains("camera") && scene["camera"].is_object()) {
        const Json& cj = scene["camera"];
        if (cj.contains("yaw") && cj["yaw"].is_number()) cam.yaw = cj["yaw"].get<float>();
        if (cj.contains("pitch") && cj["pitch"].is_number()) cam.pitch = std::clamp(cj["pitch"].get<float>(), -1.48f, 1.48f);
        if (cj.contains("distance") && cj["distance"].is_number()) cam.distance = std::clamp(cj["distance"].get<float>(), 1.2f, 80.0f);
        if (cj.contains("fov") && cj["fov"].is_number()) cam.fov = std::clamp(cj["fov"].get<float>(), 0.35f, 2.5f);
        if (cj.contains("target")) cam.target = ReadVec3(cj["target"]);
        if (cj.contains("preset") && cj["preset"].is_string()) {
            const std::string pr = cj["preset"].get<std::string>();
            if (!pr.empty() && pr != cam.lastPreset) {
                ApplyPreset(cam, pr);
                cam.lastPreset = pr;
            }
        }
    }

    const float fovScale = std::min(size.x, size.y) * cam.fov;

    ImGui::InvisibleButton(("##vp3d_" + id).c_str(), size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle);
    const bool hovered = ImGui::IsItemHovered();
    const bool active = ImGui::IsItemActive();

    const bool panDrag = (active && ImGui::IsMouseDragging(ImGuiMouseButton_Middle)) ||
                         (active && ImGui::IsMouseDragging(ImGuiMouseButton_Left) && ImGui::GetIO().KeyShift);
    if (panDrag) {
        const ImVec2 delta = ImGui::GetIO().MouseDelta;
        const float panSpeed = cam.distance * 0.0022f;
        const float cy = std::cos(cam.yaw), sy = std::sin(cam.yaw);
        const Vec3 right{cy, 0.0f, -sy};
        const Vec3 up{sy * std::sin(cam.pitch), std::cos(cam.pitch), cy * std::sin(cam.pitch)};
        cam.target = cam.target - right * (delta.x * panSpeed) + up * (delta.y * panSpeed);
    } else if (active && ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
        const ImVec2 delta = ImGui::GetIO().MouseDelta;
        cam.yaw -= delta.x * 0.01f;
        cam.pitch = std::clamp(cam.pitch + delta.y * 0.01f, -1.48f, 1.48f);
    }
    if (hovered) {
        const float wheel = ImGui::GetIO().MouseWheel;
        if (wheel != 0.0f) cam.distance = std::clamp(cam.distance * (1.0f - wheel * 0.12f), 1.2f, 80.0f);
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) || ImGui::IsKeyPressed(ImGuiKey_R)) {
            ApplyPreset(cam, "reset");
        }
    }

    const bool wireframe = scene.value("wireframe", false);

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

    // Unified depth-sorted polygon buffer for all 3D surfaces
    std::vector<DrawPoly> polys;
    std::vector<PickableItem> pickables;

    auto registerPick = [&](const std::string& itemId, const Vec3& centerWorld, float worldRadius) {
        const Projected pr = ProjectPoint(centerWorld, cam, center, fovScale);
        if (!pr.visible) return;
        const float radiusPx = std::clamp((worldRadius * fovScale) / pr.depth, 8.0f, 80.0f);
        pickables.push_back({itemId, pr.screen, radiusPx, pr.depth});
    };

    if (scene.contains("planes") && scene["planes"].is_array()) {
        for (size_t i = 0; i < scene["planes"].size(); ++i) {
            const Json& pl = scene["planes"][i];
            if (!pl.is_array() || pl.size() < 5) continue;
            const Vec3 c = ReadVec3(pl, 0);
            const float hw = pl[3].get<float>() * 0.5f;
            const float hd = pl[4].get<float>() * 0.5f;
            const std::string hex = pl.size() >= 6 && pl[5].is_string() ? pl[5].get<std::string>() : "#334155";
            PushQuad(polys, {c.x - hw, c.y, c.z - hd}, {c.x + hw, c.y, c.z - hd},
                     {c.x + hw, c.y, c.z + hd}, {c.x - hw, c.y, c.z + hd},
                     hex, IM_COL32(51, 65, 85, 220), wireframe, cam, center, fovScale);
            registerPick("plane:" + std::to_string(i), c, std::max(hw, hd));
        }
    }

    if (scene.contains("cubes") && scene["cubes"].is_array()) {
        for (size_t i = 0; i < scene["cubes"].size(); ++i) {
            const Json& cube = scene["cubes"][i];
            if (!cube.is_array() || cube.size() < 3) continue;
            const Vec3 c = ReadVec3(cube, 0);
            const float csize = cube.size() >= 4 ? cube[3].get<float>() : 1.0f;
            const std::string hex = cube.size() >= 5 && cube[4].is_string() ? cube[4].get<std::string>() : "#3b82f6";
            PushCube(polys, c, csize, hex, wireframe, cam, center, fovScale);
            registerPick("cube:" + std::to_string(i), c, csize * 0.6f);
        }
    }

    if (scene.contains("spheres") && scene["spheres"].is_array()) {
        for (size_t i = 0; i < scene["spheres"].size(); ++i) {
            const Json& s = scene["spheres"][i];
            if (!s.is_array() || s.size() < 4) continue;
            const Vec3 c = ReadVec3(s, 0);
            const float r = s[3].get<float>();
            const std::string hex = s.size() >= 5 && s[4].is_string() ? s[4].get<std::string>() : "#38bdf8";
            const int segs = s.size() >= 6 && s[5].is_number() ? s[5].get<int>() : 12;
            PushSphere(polys, c, r, segs, hex, wireframe, cam, center, fovScale);
            registerPick("sphere:" + std::to_string(i), c, r);
        }
    }

    if (scene.contains("cylinders") && scene["cylinders"].is_array()) {
        for (size_t i = 0; i < scene["cylinders"].size(); ++i) {
            const Json& cy = scene["cylinders"][i];
            if (!cy.is_array() || cy.size() < 5) continue;
            const Vec3 c = ReadVec3(cy, 0);
            const float r = cy[3].get<float>();
            const float h = cy[4].get<float>();
            const std::string hex = cy.size() >= 6 && cy[5].is_string() ? cy[5].get<std::string>() : "#a855f7";
            const int segs = cy.size() >= 7 && cy[6].is_number() ? cy[6].get<int>() : 14;
            PushCylinder(polys, c, r, h, segs, hex, wireframe, cam, center, fovScale);
            registerPick("cylinder:" + std::to_string(i), c, std::max(r, h * 0.5f));
        }
    }

    if (scene.contains("cones") && scene["cones"].is_array()) {
        for (size_t i = 0; i < scene["cones"].size(); ++i) {
            const Json& co = scene["cones"][i];
            if (!co.is_array() || co.size() < 5) continue;
            const Vec3 c = ReadVec3(co, 0);
            const float r = co[3].get<float>();
            const float h = co[4].get<float>();
            const std::string hex = co.size() >= 6 && co[5].is_string() ? co[5].get<std::string>() : "#fb923c";
            const int segs = co.size() >= 7 && co[6].is_number() ? co[6].get<int>() : 14;
            PushCone(polys, c, r, h, segs, hex, wireframe, cam, center, fovScale);
            registerPick("cone:" + std::to_string(i), c, std::max(r, h * 0.5f));
        }
    }

    if (scene.contains("triangles") && scene["triangles"].is_array()) {
        for (const Json& t : scene["triangles"]) {
            if (!t.is_array() || t.size() < 9) continue;
            const std::string hex = t.size() >= 10 && t[9].is_string() ? t[9].get<std::string>() : "#38bdf8";
            PushTri(polys, ReadVec3(t, 0), ReadVec3(t, 3), ReadVec3(t, 6), hex,
                    IM_COL32(56, 189, 248, 220), wireframe, cam, center, fovScale);
        }
    }

    // Render solid/wireframe 3D geometry via OpenGL 3 FBO + 24-bit Z-buffer when available.
    std::vector<GpuVertex3D> gpuVerts;
    gpuVerts.reserve(polys.size() * 6);
    for (const DrawPoly& p : polys) {
        const Vec3 n = Normalize(p.normal);
        auto emit = [&](const Vec3& v) {
            gpuVerts.push_back({v.x, v.y, v.z, n.x, n.y, n.z, p.rgba[0], p.rgba[1], p.rgba[2], p.rgba[3]});
        };
        if (p.count == 4) {
            emit(p.w[0]); emit(p.w[1]); emit(p.w[2]);
            emit(p.w[0]); emit(p.w[2]); emit(p.w[3]);
        } else {
            emit(p.w[0]); emit(p.w[1]); emit(p.w[2]);
        }
    }
    float mvp[16] = {};
    BuildMvpMatrix(cam, size.x, size.y, mvp);
    const float lightArr[3] = {kLightDir.x, kLightDir.y, kLightDir.z};
    float bgArr[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    const uintptr_t fboTex = RenderViewport3DFbo(
        id,
        static_cast<int>(size.x),
        static_cast<int>(size.y),
        mvp,
        lightArr,
        bgArr,
        gpuVerts,
        wireframe);

    if (fboTex != 0) {
        // Flip V because OpenGL framebuffer origin is bottom-left.
        dl->AddImage(static_cast<ImTextureID>(fboTex), pos, maxPos, ImVec2(0.0f, 1.0f), ImVec2(1.0f, 0.0f));
    } else {
        // Portable fallback: CPU depth-sorted ImDrawList polygons.
        std::sort(polys.begin(), polys.end(), [](const DrawPoly& a, const DrawPoly& b) { return a.depth > b.depth; });
        for (const DrawPoly& p : polys) {
            if (p.count == 4) {
                if (!p.wireframe) dl->AddQuadFilled(p.pts[0], p.pts[1], p.pts[2], p.pts[3], p.fill);
                dl->AddQuad(p.pts[0], p.pts[1], p.pts[2], p.pts[3], p.edge, p.wireframe ? 1.2f : 0.9f);
            } else {
                if (!p.wireframe) dl->AddTriangleFilled(p.pts[0], p.pts[1], p.pts[2], p.fill);
                dl->AddTriangle(p.pts[0], p.pts[1], p.pts[2], p.edge, p.wireframe ? 1.2f : 0.8f);
            }
        }
    }

    // 3D points
    if (scene.contains("points") && scene["points"].is_array()) {
        for (size_t i = 0; i < scene["points"].size(); ++i) {
            const Json& pt = scene["points"][i];
            if (!pt.is_array() || pt.size() < 3) continue;
            const Vec3 w = ReadVec3(pt, 0);
            const float radius = pt.size() >= 4 ? pt[3].get<float>() : 4.0f;
            const std::string hex = pt.size() >= 5 && pt[4].is_string() ? pt[4].get<std::string>() : "#38bdf8";
            const Projected pr = ProjectPoint(w, cam, center, fovScale);
            if (pr.visible) {
                dl->AddCircleFilled(pr.screen, radius, ParseHex(hex, IM_COL32(56, 189, 248, 255)));
                pickables.push_back({"point:" + std::to_string(i), pr.screen, std::max(radius + 4.0f, 8.0f), pr.depth});
            }
        }
    }

    // 3D projected labels
    if (scene.contains("labels") && scene["labels"].is_array()) {
        for (const Json& lb : scene["labels"]) {
            if (!lb.is_array() || lb.size() < 4 || !lb[3].is_string()) continue;
            const Projected pr = ProjectPoint(ReadVec3(lb, 0), cam, center, fovScale);
            if (!pr.visible) continue;
            const std::string text = lb[3].get<std::string>();
            const std::string hex = lb.size() >= 5 && lb[4].is_string() ? lb[4].get<std::string>() : "#e5e7eb";
            dl->AddText(ImVec2(pr.screen.x + 4.0f, pr.screen.y - 7.0f), ParseHex(hex, IM_COL32(229, 231, 235, 240)), text.c_str());
        }
    }

    // Simple nearest-depth object picking (hover + left-click without drag)
    std::string hoveredId;
    if (hovered) {
        const ImVec2 m = ImGui::GetIO().MousePos;
        float bestDepth = 1e9f;
        for (const PickableItem& item : pickables) {
            const float dx = m.x - item.screen.x;
            const float dy = m.y - item.screen.y;
            if (dx * dx + dy * dy <= item.radiusPx * item.radiusPx && item.depth < bestDepth) {
                bestDepth = item.depth;
                hoveredId = item.id;
            }
        }
    }
    const bool clicked = hovered && ImGui::IsMouseReleased(ImGuiMouseButton_Left) && !ImGui::IsMouseDragging(ImGuiMouseButton_Left, 3.0f);

    dl->AddText(ImVec2(pos.x + 8.0f, pos.y + 6.0f), IM_COL32(180, 185, 195, 170), "3D · drag orbit · shift/mid pan · scroll zoom · R reset");
    dl->PopClipRect();

    return {
        {"hovered", hoveredId.empty() ? Json(nullptr) : Json(hoveredId)},
        {"picked", (clicked && !hoveredId.empty()) ? Json(hoveredId) : Json(nullptr)},
        {"camera", {
            {"yaw", cam.yaw},
            {"pitch", cam.pitch},
            {"distance", cam.distance},
            {"fov", cam.fov},
            {"target", Json::array({cam.target.x, cam.target.y, cam.target.z})},
        }},
    };
}

} // namespace aui
