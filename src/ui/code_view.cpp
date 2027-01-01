#include "ui/code_view.h"
#include "ui/theme.h"
#include "imgui.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace aui {
namespace {

// VS Code / One Dark inspired syntax palette
constexpr ImU32 kColBg          = IM_COL32(20, 21, 23, 255);    // #141517
constexpr ImU32 kColActiveLine  = IM_COL32(34, 37, 42, 255);    // #22252a
constexpr ImU32 kColGutterText  = IM_COL32(92, 99, 112, 255);   // #5c6370
constexpr ImU32 kColGutterLine  = IM_COL32(42, 45, 50, 255);    // #2a2d32
constexpr ImU32 kColPlain       = IM_COL32(212, 216, 224, 255); // #d4d8e0
constexpr ImU32 kColKeyword     = IM_COL32(198, 120, 221, 255); // #c678dd pink-purple
constexpr ImU32 kColString      = IM_COL32(152, 195, 121, 255); // #98c379 soft green
constexpr ImU32 kColNumber      = IM_COL32(209, 154, 102, 255); // #d19a66 amber
constexpr ImU32 kColComment     = IM_COL32(106, 115, 125, 255); // #6a737d muted gray
constexpr ImU32 kColType        = IM_COL32(78, 201, 176, 255);  // #4ec9b0 cyan-teal
constexpr ImU32 kColFunc        = IM_COL32(97, 175, 239, 255);  // #61afef blue
constexpr ImU32 kColPunct       = IM_COL32(145, 152, 161, 255); // #9198a1
constexpr ImU32 kColJsonKey     = IM_COL32(156, 220, 254, 255); // #9cdcfe

// Diff palette
constexpr ImU32 kDiffAddBg      = IM_COL32(18, 38, 30, 255);    // #12261e
constexpr ImU32 kDiffAddGutter  = IM_COL32(24, 52, 38, 255);
constexpr ImU32 kDiffAddMarker  = IM_COL32(63, 185, 80, 255);   // #3fb950
constexpr ImU32 kDiffAddText    = IM_COL32(175, 245, 180, 255); // #aff5b4

constexpr ImU32 kDiffDelBg      = IM_COL32(45, 20, 24, 255);    // #2d1418
constexpr ImU32 kDiffDelGutter  = IM_COL32(61, 26, 31, 255);
constexpr ImU32 kDiffDelMarker  = IM_COL32(248, 81, 73, 255);   // #f85149
constexpr ImU32 kDiffDelText    = IM_COL32(255, 220, 215, 255); // #ffdcd7

constexpr ImU32 kDiffHunkBg     = IM_COL32(26, 36, 51, 255);    // #1a2433
constexpr ImU32 kDiffHunkText   = IM_COL32(121, 192, 255, 255); // #79c0ff

constexpr ImU32 kDiffFileBg     = IM_COL32(29, 32, 38, 255);    // #1d2026
constexpr ImU32 kDiffFileText   = IM_COL32(201, 209, 217, 255); // #c9d1d9

enum class LangKind {
    Plain,
    CStyle,
    Python,
    Json,
    IniOrToml,
    Shell,
    Markdown,
};

LangKind DetectLang(const std::string& raw) {
    std::string l = raw;
    std::transform(l.begin(), l.end(), l.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (l.empty()) return LangKind::Plain;
    if (l == "py" || l == "python" || l == "pyi") return LangKind::Python;
    if (l == "json" || l == "jsonc") return LangKind::Json;
    if (l == "sh" || l == "bash" || l == "zsh" || l == "shell") return LangKind::Shell;
    if (l == "ini" || l == "toml" || l == "yaml" || l == "yml" || l == "cfg" || l == "conf") return LangKind::IniOrToml;
    if (l == "md" || l == "markdown") return LangKind::Markdown;
    if (l == "js" || l == "mjs" || l == "cjs" || l == "jsx" || l == "ts" || l == "tsx" ||
        l == "javascript" || l == "typescript" || l == "c" || l == "cpp" || l == "cc" ||
        l == "cxx" || l == "h" || l == "hpp" || l == "c++" || l == "zig" || l == "rs" ||
        l == "rust" || l == "go" || l == "java" || l == "cs" || l == "css") {
        return LangKind::CStyle;
    }
    return LangKind::Plain;
}

bool IsKeyword(LangKind kind, std::string_view word) {
    if (kind == LangKind::Python) {
        static const std::unordered_set<std::string_view> kw = {
            "def", "class", "import", "from", "as", "return", "if", "elif", "else",
            "for", "while", "break", "continue", "pass", "try", "except", "finally",
            "raise", "with", "yield", "lambda", "and", "or", "not", "in", "is",
            "None", "True", "False", "global", "nonlocal", "async", "await", "assert", "del",
        };
        return kw.contains(word);
    }
    if (kind == LangKind::Json) {
        return word == "true" || word == "false" || word == "null";
    }
    if (kind == LangKind::Shell) {
        static const std::unordered_set<std::string_view> kw = {
            "if", "then", "else", "elif", "fi", "for", "while", "do", "done",
            "case", "esac", "function", "return", "export", "local", "echo", "exit", "source", "in",
        };
        return kw.contains(word);
    }
    if (kind == LangKind::IniOrToml) {
        return word == "true" || word == "false" || word == "True" || word == "False" || word == "null";
    }
    if (kind == LangKind::CStyle) {
        static const std::unordered_set<std::string_view> kw = {
            "import", "export", "from", "const", "let", "var", "function", "return",
            "if", "else", "for", "while", "do", "switch", "case", "break", "continue",
            "default", "try", "catch", "finally", "throw", "new", "delete", "typeof",
            "instanceof", "interface", "type", "extends", "implements", "class", "struct",
            "enum", "namespace", "using", "public", "private", "protected", "static",
            "inline", "constexpr", "template", "typename", "auto", "void", "bool",
            "int", "float", "double", "char", "size_t", "true", "false", "null", "nullptr",
            "undefined", "async", "await", "fn", "pub", "mut", "impl", "match", "use",
            "mod", "package", "func", "defer", "go", "select", "chan", "map", "range",
            "include", "define", "ifdef", "ifndef", "endif", "pragma", "override", "virtual",
        };
        return kw.contains(word);
    }
    return false;
}

bool IsIdentStart(unsigned char c) { return std::isalpha(c) || c == '_' || c == '$'; }
bool IsIdentChar(unsigned char c) { return std::isalnum(c) || c == '_' || c == '$'; }

std::vector<std::string_view> SplitLines(const std::string& text) {
    std::vector<std::string_view> lines;
    size_t start = 0;
    while (start <= text.size()) {
        size_t pos = text.find('\n', start);
        if (pos == std::string::npos) {
            lines.emplace_back(text.data() + start, text.size() - start);
            break;
        }
        size_t len = pos - start;
        if (len > 0 && text[start + len - 1] == '\r') --len;
        lines.emplace_back(text.data() + start, len);
        start = pos + 1;
    }
    return lines;
}

void DrawSpan(ImDrawList* dl, ImFont* font, float fontSize, float& x, float y, std::string_view sv, ImU32 col) {
    if (sv.empty()) return;
    // Expand tabs cleanly to 4 spaces
    std::string buf;
    const char* data = sv.data();
    size_t len = sv.size();
    if (sv.find('\t') != std::string_view::npos) {
        buf.reserve(len + 8);
        for (char c : sv) {
            if (c == '\t') buf.append("    ");
            else buf.push_back(c);
        }
        data = buf.data();
        len = buf.size();
    }
    dl->AddText(font, fontSize, ImVec2(x, y), col, data, data + len);
    x += font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, data, data + len).x;
}

void DrawHighlightedLine(ImDrawList* dl, ImFont* font, float fontSize, float startX, float y, std::string_view line, LangKind kind) {
    float x = startX;
    if (kind == LangKind::Plain || line.empty()) {
        DrawSpan(dl, font, fontSize, x, y, line, kColPlain);
        return;
    }

    if (kind == LangKind::Markdown) {
        size_t lead = 0;
        while (lead < line.size() && line[lead] == ' ') ++lead;
        if (lead < line.size() && line[lead] == '#') {
            DrawSpan(dl, font, fontSize, x, y, line, kColFunc);
            return;
        }
        if (lead + 2 < line.size() && line.substr(lead, 3) == "```") {
            DrawSpan(dl, font, fontSize, x, y, line, kColComment);
            return;
        }
        DrawSpan(dl, font, fontSize, x, y, line, kColPlain);
        return;
    }

    const bool hashComment = (kind == LangKind::Python || kind == LangKind::Shell || kind == LangKind::IniOrToml);
    const bool slashComment = (kind == LangKind::CStyle || kind == LangKind::Json);

    size_t i = 0;
    const size_t n = line.size();
    while (i < n) {
        unsigned char c = static_cast<unsigned char>(line[i]);

        // Comments to end of line
        if (hashComment && c == '#') {
            DrawSpan(dl, font, fontSize, x, y, line.substr(i), kColComment);
            return;
        }
        if (slashComment && c == '/' && i + 1 < n && line[i + 1] == '/') {
            DrawSpan(dl, font, fontSize, x, y, line.substr(i), kColComment);
            return;
        }
        if (slashComment && c == '/' && i + 1 < n && line[i + 1] == '*') {
            size_t end = line.find("*/", i + 2);
            if (end == std::string_view::npos) {
                DrawSpan(dl, font, fontSize, x, y, line.substr(i), kColComment);
                return;
            }
            DrawSpan(dl, font, fontSize, x, y, line.substr(i, end + 2 - i), kColComment);
            i = end + 2;
            continue;
        }

        // INI/TOML section header `[section]`
        if (kind == LangKind::IniOrToml && i == 0 && c == '[') {
            DrawSpan(dl, font, fontSize, x, y, line, kColType);
            return;
        }

        // Strings
        if (c == '"' || c == '\'' || c == '`') {
            char quote = static_cast<char>(c);
            size_t j = i + 1;
            while (j < n) {
                if (line[j] == '\\' && j + 1 < n) {
                    j += 2;
                    continue;
                }
                if (line[j] == quote) {
                    ++j;
                    break;
                }
                ++j;
            }
            ImU32 scol = kColString;
            if (kind == LangKind::Json && quote == '"') {
                size_t k = j;
                while (k < n && (line[k] == ' ' || line[k] == '\t')) ++k;
                if (k < n && line[k] == ':') scol = kColJsonKey;
            }
            DrawSpan(dl, font, fontSize, x, y, line.substr(i, j - i), scol);
            i = j;
            continue;
        }

        // Python decorator
        if (kind == LangKind::Python && c == '@') {
            size_t j = i + 1;
            while (j < n && (IsIdentChar(static_cast<unsigned char>(line[j])) || line[j] == '.')) ++j;
            DrawSpan(dl, font, fontSize, x, y, line.substr(i, j - i), kColFunc);
            i = j;
            continue;
        }

        // Numbers
        if (std::isdigit(c)) {
            size_t j = i + 1;
            while (j < n && (std::isalnum(static_cast<unsigned char>(line[j])) || line[j] == '.' || line[j] == '_')) ++j;
            DrawSpan(dl, font, fontSize, x, y, line.substr(i, j - i), kColNumber);
            i = j;
            continue;
        }

        // Identifiers / keywords / types / function calls
        if (IsIdentStart(c)) {
            size_t j = i + 1;
            while (j < n && IsIdentChar(static_cast<unsigned char>(line[j]))) ++j;
            std::string_view word = line.substr(i, j - i);
            ImU32 col = kColPlain;
            if (IsKeyword(kind, word)) {
                col = kColKeyword;
            } else {
                size_t k = j;
                while (k < n && (line[k] == ' ' || line[k] == '\t')) ++k;
                if (k < n && line[k] == '(') {
                    col = kColFunc;
                } else if (std::isupper(static_cast<unsigned char>(word[0]))) {
                    col = kColType;
                }
            }
            DrawSpan(dl, font, fontSize, x, y, word, col);
            i = j;
            continue;
        }

        // Whitespace / punctuation
        if (c == ' ' || c == '\t') {
            size_t j = i + 1;
            while (j < n && (line[j] == ' ' || line[j] == '\t')) ++j;
            DrawSpan(dl, font, fontSize, x, y, line.substr(i, j - i), kColPlain);
            i = j;
            continue;
        }

        size_t j = i + 1;
        while (j < n) {
            unsigned char nc = static_cast<unsigned char>(line[j]);
            if (IsIdentStart(nc) || std::isdigit(nc) || nc == '"' || nc == '\'' || nc == '`' ||
                nc == ' ' || nc == '\t' || nc == '#' || nc == '/' || nc == '@') {
                break;
            }
            ++j;
        }
        DrawSpan(dl, font, fontSize, x, y, line.substr(i, j - i), kColPunct);
        i = j;
    }
}

void ParseHunkHeader(std::string_view line, int& oldLine, int& newLine) {
    // @@ -oldStart,oldCount +newStart,newCount @@
    size_t minus = line.find('-');
    if (minus != std::string_view::npos) {
        oldLine = std::atoi(std::string(line.substr(minus + 1)).c_str());
    }
    size_t plus = line.find('+');
    if (plus != std::string_view::npos) {
        newLine = std::atoi(std::string(line.substr(plus + 1)).c_str());
    }
}

} // namespace

void DrawCodeView(const std::string& id,
                  const std::string& code,
                  const std::string& lang,
                  float width,
                  float height,
                  int activeLine) {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, kColBg);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 4.0f));
    const ImGuiWindowFlags flags = ImGuiWindowFlags_HorizontalScrollbar;
    if (ImGui::BeginChild(id.c_str(), ImVec2(width, height), ImGuiChildFlags_None, flags)) {
        ImFont* font = GetFonts().mono ? GetFonts().mono : ImGui::GetFont();
        const float fontSize = ImGui::GetFontSize();
        const float lineH = std::round(fontSize * 1.48f);
        const LangKind kind = DetectLang(lang);
        const auto lines = SplitLines(code);
        const int totalLines = static_cast<int>(lines.size());

        const int digits = std::max(2, static_cast<int>(std::to_string(totalLines).size()));
        const float charW = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, "0").x;
        const float gutterW = std::round(digits * charW + 22.0f);
        const float codePadX = 14.0f;

        float maxContentW = gutterW + codePadX + 20.0f;
        for (const auto& lv : lines) {
            const float approxW = gutterW + codePadX + static_cast<float>(lv.size()) * charW + 24.0f;
            if (approxW > maxContentW) maxContentW = approxW;
        }
        const float availW = ImGui::GetContentRegionAvail().x;
        const float drawW = std::max(availW, maxContentW);
        const float totalH = std::max(1.0f, static_cast<float>(totalLines) * lineH + 12.0f);

        const ImVec2 origin = ImGui::GetCursorScreenPos();
        ImDrawList* dl = ImGui::GetWindowDrawList();

        // Reserve scrollable area
        ImGui::Dummy(ImVec2(drawW, totalH));

        // Vertical clipping for high FPS on large files
        const float scrollY = ImGui::GetScrollY();
        const float viewH = ImGui::GetWindowHeight();
        const int firstIdx = std::max(0, static_cast<int>(std::floor((scrollY - lineH) / lineH)));
        const int lastIdx = std::min(totalLines, static_cast<int>(std::ceil((scrollY + viewH + lineH) / lineH)));

        // Subtle gutter separator
        dl->AddLine(
            ImVec2(origin.x + gutterW, origin.y),
            ImVec2(origin.x + gutterW, origin.y + totalH),
            kColGutterLine,
            1.0f
        );

        char numBuf[24];
        for (int i = firstIdx; i < lastIdx; ++i) {
            const float y = origin.y + static_cast<float>(i) * lineH;
            const int lineNo = i + 1;
            if (activeLine > 0 && lineNo == activeLine) {
                dl->AddRectFilled(ImVec2(origin.x, y), ImVec2(origin.x + drawW, y + lineH), kColActiveLine);
            }

            std::snprintf(numBuf, sizeof(numBuf), "%*d", digits, lineNo);
            const float textY = y + std::round((lineH - fontSize) * 0.5f);
            dl->AddText(font, fontSize, ImVec2(origin.x + 10.0f, textY), kColGutterText, numBuf);

            DrawHighlightedLine(dl, font, fontSize, origin.x + gutterW + codePadX, textY, lines[i], kind);
        }
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
}

void DrawDiffView(const std::string& id,
                  const std::string& diffText,
                  float width,
                  float height) {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, kColBg);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 4.0f));
    const ImGuiWindowFlags flags = ImGuiWindowFlags_HorizontalScrollbar;
    if (ImGui::BeginChild(id.c_str(), ImVec2(width, height), ImGuiChildFlags_None, flags)) {
        ImFont* font = GetFonts().mono ? GetFonts().mono : ImGui::GetFont();
        const float fontSize = ImGui::GetFontSize();
        const float lineH = std::round(fontSize * 1.48f);
        const float charW = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, "0").x;
        const auto lines = SplitLines(diffText);
        const int totalLines = static_cast<int>(lines.size());

        const float oldColW = std::round(4.0f * charW + 10.0f);
        const float newColW = std::round(4.0f * charW + 10.0f);
        const float markColW = std::round(charW + 10.0f);
        const float gutterW = oldColW + newColW + markColW;
        const float textPadX = 8.0f;

        float maxW = gutterW + textPadX + 20.0f;
        for (const auto& lv : lines) {
            const float w = gutterW + textPadX + static_cast<float>(lv.size()) * charW + 24.0f;
            if (w > maxW) maxW = w;
        }
        const float drawW = std::max(ImGui::GetContentRegionAvail().x, maxW);
        const float totalH = std::max(1.0f, static_cast<float>(totalLines) * lineH + 12.0f);

        const ImVec2 origin = ImGui::GetCursorScreenPos();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImGui::Dummy(ImVec2(drawW, totalH));

        int oldLine = 0;
        int newLine = 0;
        const float scrollY = ImGui::GetScrollY();
        const float viewH = ImGui::GetWindowHeight();
        const float minY = scrollY - lineH;
        const float maxY = scrollY + viewH + lineH;

        char buf[32];
        for (int i = 0; i < totalLines; ++i) {
            const std::string_view lv = lines[i];
            const float relY = static_cast<float>(i) * lineH;
            const float y = origin.y + relY;
            const float textY = y + std::round((lineH - fontSize) * 0.5f);
            const bool visible = (relY >= minY && relY <= maxY);

            if (lv.starts_with("diff --git ")) {
                if (visible) {
                    dl->AddRectFilled(ImVec2(origin.x, y), ImVec2(origin.x + drawW, y + lineH), kDiffFileBg);
                    std::string header = "  " + std::string(lv.substr(11));
                    dl->AddText(font, fontSize, ImVec2(origin.x + 8.0f, textY), kDiffFileText, header.c_str());
                }
                continue;
            }
            if (lv.starts_with("index ") || lv.starts_with("--- ") || lv.starts_with("+++ ") ||
                lv.starts_with("new file ") || lv.starts_with("deleted file ")) {
                if (visible) {
                    dl->AddText(font, fontSize, ImVec2(origin.x + 12.0f, textY), kColComment, lv.data(), lv.data() + lv.size());
                }
                continue;
            }
            if (lv.starts_with("@@")) {
                ParseHunkHeader(lv, oldLine, newLine);
                if (visible) {
                    dl->AddRectFilled(ImVec2(origin.x, y), ImVec2(origin.x + drawW, y + lineH), kDiffHunkBg);
                    dl->AddText(font, fontSize, ImVec2(origin.x + 12.0f, textY), kDiffHunkText, lv.data(), lv.data() + lv.size());
                }
                continue;
            }

            if (lv.starts_with("+")) {
                if (visible) {
                    dl->AddRectFilled(ImVec2(origin.x, y), ImVec2(origin.x + drawW, y + lineH), kDiffAddBg);
                    dl->AddRectFilled(ImVec2(origin.x, y), ImVec2(origin.x + gutterW, y + lineH), kDiffAddGutter);
                    if (newLine > 0) {
                        std::snprintf(buf, sizeof(buf), "%4d", newLine);
                        dl->AddText(font, fontSize, ImVec2(origin.x + oldColW + 4.0f, textY), kDiffAddMarker, buf);
                    }
                    dl->AddText(font, fontSize, ImVec2(origin.x + oldColW + newColW + 4.0f, textY), kDiffAddMarker, "+");
                    float tx = origin.x + gutterW + textPadX;
                    DrawSpan(dl, font, fontSize, tx, textY, lv.substr(1), kDiffAddText);
                }
                ++newLine;
                continue;
            }

            if (lv.starts_with("-")) {
                if (visible) {
                    dl->AddRectFilled(ImVec2(origin.x, y), ImVec2(origin.x + drawW, y + lineH), kDiffDelBg);
                    dl->AddRectFilled(ImVec2(origin.x, y), ImVec2(origin.x + gutterW, y + lineH), kDiffDelGutter);
                    if (oldLine > 0) {
                        std::snprintf(buf, sizeof(buf), "%4d", oldLine);
                        dl->AddText(font, fontSize, ImVec2(origin.x + 4.0f, textY), kDiffDelMarker, buf);
                    }
                    dl->AddText(font, fontSize, ImVec2(origin.x + oldColW + newColW + 4.0f, textY), kDiffDelMarker, "-");
                    float tx = origin.x + gutterW + textPadX;
                    DrawSpan(dl, font, fontSize, tx, textY, lv.substr(1), kDiffDelText);
                }
                ++oldLine;
                continue;
            }

            if (visible) {
                if (oldLine > 0) {
                    std::snprintf(buf, sizeof(buf), "%4d", oldLine);
                    dl->AddText(font, fontSize, ImVec2(origin.x + 4.0f, textY), kColGutterText, buf);
                }
                if (newLine > 0) {
                    std::snprintf(buf, sizeof(buf), "%4d", newLine);
                    dl->AddText(font, fontSize, ImVec2(origin.x + oldColW + 4.0f, textY), kColGutterText, buf);
                }
                float tx = origin.x + gutterW + textPadX;
                std::string_view content = (!lv.empty() && lv[0] == ' ') ? lv.substr(1) : lv;
                DrawSpan(dl, font, fontSize, tx, textY, content, kColPlain);
            }
            if (oldLine > 0) ++oldLine;
            if (newLine > 0) ++newLine;
        }
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
}

} // namespace aui
