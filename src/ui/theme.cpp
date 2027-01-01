#include "ui/theme.h"
#include "imgui.h"
#include <cstdio>
#include <filesystem>
#include <vector>

namespace aui {
namespace {

UiFonts g_fonts;

const char* FirstExisting(std::initializer_list<const char*> paths) {
    std::error_code ec;
    for (const char* path : paths) {
        if (std::filesystem::is_regular_file(path, ec)) return path;
    }
    return nullptr;
}

} // namespace

const UiFonts& GetFonts() { return g_fonts; }

void LoadUiFonts(float scale, const std::filesystem::path& appDir) {
    ImFontAtlas* atlas = ImGui::GetIO().Fonts;
    const float uiSize = 15.0f * (scale > 0.0f ? scale : 1.0f);
    const float monoSize = 13.5f * (scale > 0.0f ? scale : 1.0f);

    const char* sansPath = FirstExisting({
        // Linux
        "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        // macOS
        "/System/Library/Fonts/SFNS.ttf",
        "/System/Library/Fonts/Helvetica.ttc",
        // Windows
        "C:\\Windows\\Fonts\\segoeui.ttf",
    });

    if (sansPath) {
        ImFontConfig cfg;
        cfg.OversampleH = 2;
        cfg.OversampleV = 2;
        g_fonts.regular = atlas->AddFontFromFileTTF(sansPath, uiSize, &cfg);
    }
    if (!g_fonts.regular) {
        g_fonts.regular = atlas->AddFontDefault();
    }

    // Fallback font for arrows, dashes, bullets, checkmarks (→, —, •, ✓, …) so they never render as .
    static const ImWchar kSymbolRanges[] = {
        0x2000, 0x206F, // General Punctuation (—, …, •, smart quotes)
        0x2190, 0x21FF, // Arrows (→, ←, ↑, ↓, ↔)
        0x2500, 0x257F, // Box Drawing
        0x25A0, 0x25FF, // Geometric Shapes
        0x2600, 0x27BF, // Misc Symbols & Dingbats (✓, ✗, etc.)
        0,
    };
    const char* symbolPath = FirstExisting({
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/noto/NotoSansSymbols2-Regular.ttf",
        "C:\\Windows\\Fonts\\seguisym.ttf",
    });
    if (symbolPath && g_fonts.regular) {
        ImFontConfig symCfg;
        symCfg.MergeMode = true;
        symCfg.PixelSnapH = true;
        atlas->AddFontFromFileTTF(symbolPath, uiSize, &symCfg, kSymbolRanges);
    }

    std::string iconPathStr;
    {
        std::error_code iec;
        const std::vector<std::filesystem::path> iconCandidates = {
            appDir.empty() ? std::filesystem::path{} : (appDir / "assets/icons/lucide.ttf"),
            "assets/icons/lucide.ttf",
            "../assets/icons/lucide.ttf",
        };
        for (const auto& p : iconCandidates) {
            if (!p.empty() && std::filesystem::is_regular_file(p, iec)) {
                iconPathStr = p.string();
                break;
            }
        }
    }
    const char* iconPath = iconPathStr.empty() ? nullptr : iconPathStr.c_str();
    if (iconPath && g_fonts.regular) {
        ImFontConfig icons;
        icons.MergeMode = true;
        icons.PixelSnapH = true;
        icons.GlyphOffset = ImVec2(0.0f, 1.5f);
        atlas->AddFontFromFileTTF(iconPath, uiSize * 0.95f, &icons);
    }

    const char* boldPath = FirstExisting({
        "/usr/share/fonts/truetype/noto/NotoSans-Bold.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationSans-Bold.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
        "C:\\Windows\\Fonts\\segoeuib.ttf",
    });
    if (boldPath) {
        ImFontConfig cfg;
        cfg.OversampleH = 2;
        cfg.OversampleV = 2;
        g_fonts.bold = atlas->AddFontFromFileTTF(boldPath, uiSize, &cfg);
        if (symbolPath && g_fonts.bold) {
            ImFontConfig symCfg;
            symCfg.MergeMode = true;
            symCfg.PixelSnapH = true;
            atlas->AddFontFromFileTTF(symbolPath, uiSize, &symCfg, kSymbolRanges);
        }
    }
    if (!g_fonts.bold) g_fonts.bold = g_fonts.regular;

    const char* monoPath = FirstExisting({
        "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationMono-Regular.ttf",
        "/System/Library/Fonts/Menlo.ttc",
        "C:\\Windows\\Fonts\\consola.ttf",
    });
    if (monoPath) {
        ImFontConfig cfg;
        cfg.OversampleH = 2;
        g_fonts.mono = atlas->AddFontFromFileTTF(monoPath, monoSize, &cfg);
    }
    if (!g_fonts.mono) {
        g_fonts.mono = g_fonts.regular;
    }

    ImGui::GetIO().FontDefault = g_fonts.regular;
}

bool ParseHexColor(const std::string& hex, float out[4]) {
    if (hex.size() != 7 && hex.size() != 9) return false;
    if (hex[0] != '#') return false;
    unsigned int r = 0, g = 0, b = 0, a = 255;
    if (hex.size() == 7) {
        if (std::sscanf(hex.c_str() + 1, "%02x%02x%02x", &r, &g, &b) != 3) return false;
    } else {
        if (std::sscanf(hex.c_str() + 1, "%02x%02x%02x%02x", &r, &g, &b, &a) != 4) return false;
    }
    out[0] = static_cast<float>(r) / 255.0f;
    out[1] = static_cast<float>(g) / 255.0f;
    out[2] = static_cast<float>(b) / 255.0f;
    out[3] = static_cast<float>(a) / 255.0f;
    return true;
}

void ApplyTheme(const ThemeColors& theme) {
    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding = 0.0f;
    style.ChildRounding = 6.0f;
    style.FrameRounding = 5.0f;
    style.PopupRounding = 6.0f;
    style.ScrollbarRounding = 6.0f;
    style.GrabRounding = 4.0f;
    style.TabRounding = 4.0f;
    style.ScrollbarSize = 9.0f;
    style.WindowPadding = ImVec2(14.0f, 12.0f);
    style.FramePadding = ImVec2(10.0f, 6.0f);
    style.ItemSpacing = ImVec2(8.0f, 8.0f);
    style.WindowBorderSize = 1.0f;
    style.ChildBorderSize = 0.0f;
    style.FrameBorderSize = 0.0f;
    style.TabBorderSize = 0.0f;
    style.TabBarBorderSize = 1.0f;
    style.DockingSeparatorSize = 2.0f;
    style.WindowMenuButtonPosition = ImGuiDir_None;

    ImVec4* colors = style.Colors;
    const ImVec4 bg(theme.bg[0], theme.bg[1], theme.bg[2], theme.bg[3]);
    const ImVec4 panel(theme.panel[0], theme.panel[1], theme.panel[2], theme.panel[3]);
    const ImVec4 accent(theme.accent[0], theme.accent[1], theme.accent[2], theme.accent[3]);
    const ImVec4 text(theme.text[0], theme.text[1], theme.text[2], theme.text[3]);

    // Refined neutral VS Code / Linear / NextEditor-style charcoal palette.
    const ImVec4 title(0.067f, 0.067f, 0.071f, 1.0f);     // #111112
    const ImVec4 field(0.078f, 0.078f, 0.082f, 1.0f);     // #141415
    const ImVec4 surface(0.145f, 0.149f, 0.157f, 1.0f);   // #252628
    const ImVec4 hover(0.188f, 0.192f, 0.204f, 1.0f);     // #303134
    const ImVec4 active(0.227f, 0.235f, 0.251f, 1.0f);    // #3a3c40
    const ImVec4 line(0.165f, 0.169f, 0.180f, 1.0f);      // #2a2b2e
    const ImVec4 muted(0.55f, 0.56f, 0.59f, 1.0f);
    const ImVec4 transparent(0.0f, 0.0f, 0.0f, 0.0f);

    colors[ImGuiCol_Text] = text;
    colors[ImGuiCol_TextDisabled] = muted;
    colors[ImGuiCol_WindowBg] = panel;
    colors[ImGuiCol_ChildBg] = transparent;
    colors[ImGuiCol_PopupBg] = ImVec4(0.125f, 0.129f, 0.133f, 1.0f);
    colors[ImGuiCol_Border] = line;
    colors[ImGuiCol_FrameBg] = field;
    colors[ImGuiCol_FrameBgHovered] = ImVec4(0.11f, 0.11f, 0.12f, 1.0f);
    colors[ImGuiCol_FrameBgActive] = ImVec4(0.07f, 0.07f, 0.08f, 1.0f);
    colors[ImGuiCol_TitleBg] = panel;
    colors[ImGuiCol_TitleBgActive] = panel;
    colors[ImGuiCol_TitleBgCollapsed] = panel;
    colors[ImGuiCol_MenuBarBg] = title;
    colors[ImGuiCol_ScrollbarBg] = transparent;
    colors[ImGuiCol_ScrollbarGrab] = ImVec4(0.29f, 0.29f, 0.30f, 0.85f);
    colors[ImGuiCol_ScrollbarGrabHovered] = ImVec4(0.38f, 0.38f, 0.40f, 0.95f);
    colors[ImGuiCol_ScrollbarGrabActive] = ImVec4(0.46f, 0.46f, 0.48f, 1.0f);
    colors[ImGuiCol_CheckMark] = accent;
    colors[ImGuiCol_SliderGrab] = ImVec4(0.75f, 0.76f, 0.78f, 1.0f);
    colors[ImGuiCol_SliderGrabActive] = accent;
    colors[ImGuiCol_Button] = surface;
    colors[ImGuiCol_ButtonHovered] = hover;
    colors[ImGuiCol_ButtonActive] = active;
    colors[ImGuiCol_Header] = hover;
    colors[ImGuiCol_HeaderHovered] = active;
    colors[ImGuiCol_HeaderActive] = ImVec4(accent.x, accent.y, accent.z, 0.35f);
    colors[ImGuiCol_Separator] = line;
    colors[ImGuiCol_SeparatorHovered] = ImVec4(0.42f, 0.42f, 0.44f, 1.0f);
    colors[ImGuiCol_SeparatorActive] = accent;
    colors[ImGuiCol_ResizeGrip] = transparent;
    colors[ImGuiCol_ResizeGripHovered] = hover;
    colors[ImGuiCol_ResizeGripActive] = muted;
    colors[ImGuiCol_Tab] = transparent;
    colors[ImGuiCol_TabDimmed] = transparent;
    colors[ImGuiCol_TabHovered] = hover;
    colors[ImGuiCol_TabSelected] = panel;
    colors[ImGuiCol_TabDimmedSelected] = panel;
    colors[ImGuiCol_TabSelectedOverline] = transparent;
    colors[ImGuiCol_TabDimmedSelectedOverline] = transparent;
    colors[ImGuiCol_DockingEmptyBg] = bg;
    colors[ImGuiCol_DockingPreview] = ImVec4(accent.x, accent.y, accent.z, 0.24f);
    colors[ImGuiCol_BorderShadow] = transparent;
    colors[ImGuiCol_TextSelectedBg] = ImVec4(accent.x, accent.y, accent.z, 0.35f);
    colors[ImGuiCol_DragDropTarget] = accent;
    colors[ImGuiCol_NavCursor] = accent;
}

} // namespace aui
