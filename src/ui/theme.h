#pragma once
#include <filesystem>
#include <string>

struct ImFont;

namespace aui {

struct ThemeColors {
    std::string name = "Obsidian";
    float bg[4] = {0.075f, 0.078f, 0.082f, 1.0f};      // #131415 deep canvas
    float panel[4] = {0.098f, 0.102f, 0.106f, 1.0f};   // #191a1b panel
    float accent[4] = {0.35f, 0.62f, 0.96f, 1.0f};     // subtle clean blue accent
    float text[4] = {0.88f, 0.89f, 0.91f, 1.0f};       // soft off-white
};

struct UiFonts {
    ImFont* regular = nullptr;
    ImFont* bold = nullptr;
    ImFont* mono = nullptr;
};

const UiFonts& GetFonts();
void LoadUiFonts(float scale, const std::filesystem::path& appDir = {});
void ApplyTheme(const ThemeColors& theme);
bool ParseHexColor(const std::string& hex, float out[4]);

} // namespace aui
