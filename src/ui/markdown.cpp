#include "ui/markdown.h"
#include "ui/theme.h"
#include "imgui.h"
#include <algorithm>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace aui {
namespace {

struct InlineSpan {
    enum class Kind { Plain, Bold, Code, Link };
    Kind kind = Kind::Plain;
    std::string text;
    std::string url;
};

std::vector<InlineSpan> ParseInlineSpans(std::string_view line) {
    std::vector<InlineSpan> spans;
    size_t i = 0;

    while (i < line.size()) {
        // Inline code: `...`
        if (line[i] == '`') {
            const size_t end = line.find('`', i + 1);
            if (end != std::string_view::npos && end > i + 1) {
                spans.push_back({InlineSpan::Kind::Code, std::string(line.substr(i + 1, end - i - 1)), ""});
                i = end + 1;
                continue;
            }
        }

        // Bold: **...**
        if (i + 1 < line.size() && line[i] == '*' && line[i + 1] == '*') {
            const size_t end = line.find("**", i + 2);
            if (end != std::string_view::npos && end > i + 2) {
                spans.push_back({InlineSpan::Kind::Bold, std::string(line.substr(i + 2, end - i - 2)), ""});
                i = end + 2;
                continue;
            }
        }

        // Link: [label](url)
        if (line[i] == '[') {
            const size_t closeBracket = line.find(']', i + 1);
            if (closeBracket != std::string_view::npos &&
                closeBracket + 1 < line.size() && line[closeBracket + 1] == '(') {
                const size_t closeParen = line.find(')', closeBracket + 2);
                if (closeParen != std::string_view::npos) {
                    spans.push_back({
                        InlineSpan::Kind::Link,
                        std::string(line.substr(i + 1, closeBracket - i - 1)),
                        std::string(line.substr(closeBracket + 2, closeParen - closeBracket - 2)),
                    });
                    i = closeParen + 1;
                    continue;
                }
            }
        }

        // Plain run until next special token
        size_t next = line.size();
        for (const char* marker : {"`", "**", "["}) {
            const size_t pos = line.find(marker, i + (line[i] == marker[0] ? 1 : 0));
            if (pos != std::string_view::npos && pos < next) next = pos;
        }
        spans.push_back({InlineSpan::Kind::Plain, std::string(line.substr(i, next - i)), ""});
        i = next;
    }

    return spans;
}

void DrawInlineMarkdown(std::string_view line, const float accent[4]) {
    const ImVec4 accentCol(accent[0], accent[1], accent[2], 1.0f);
    const ImVec4 codeBg(0.16f, 0.17f, 0.19f, 1.0f);
    const ImVec4 codeText(0.92f, 0.80f, 0.56f, 1.0f);
    const ImVec4 bright(0.96f, 0.97f, 0.99f, 1.0f);
    const UiFonts& fonts = GetFonts();

    const std::vector<InlineSpan> spans = ParseInlineSpans(line);
    if (spans.empty()) {
        ImGui::Spacing();
        return;
    }

    const float rightLimit = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
    bool lineStarted = false;

    for (const InlineSpan& span : spans) {
        if (span.kind == InlineSpan::Kind::Code) {
            if (fonts.mono) ImGui::PushFont(fonts.mono);
            const ImVec2 sz = ImGui::CalcTextSize(span.text.c_str());
            if (lineStarted && ImGui::GetItemRectMax().x + sz.x + 6.0f > rightLimit) {
                lineStarted = false;
            }
            if (lineStarted) ImGui::SameLine(0.0f, 0.0f);
            const ImVec2 pos = ImGui::GetCursorScreenPos();
            ImGui::GetWindowDrawList()->AddRectFilled(
                ImVec2(pos.x - 2.0f, pos.y - 1.0f),
                ImVec2(pos.x + sz.x + 2.0f, pos.y + sz.y + 1.0f),
                ImGui::ColorConvertFloat4ToU32(codeBg), 3.0f);
            ImGui::TextColored(codeText, "%s", span.text.c_str());
            if (fonts.mono) ImGui::PopFont();
            lineStarted = true;
            continue;
        }

        if (span.kind == InlineSpan::Kind::Bold) {
            if (fonts.bold) ImGui::PushFont(fonts.bold);
            const ImVec2 sz = ImGui::CalcTextSize(span.text.c_str());
            if (lineStarted && ImGui::GetItemRectMax().x + sz.x > rightLimit) {
                lineStarted = false;
            }
            if (lineStarted) ImGui::SameLine(0.0f, 0.0f);
            ImGui::TextColored(bright, "%s", span.text.c_str());
            if (fonts.bold) ImGui::PopFont();
            lineStarted = true;
            continue;
        }

        if (span.kind == InlineSpan::Kind::Link) {
            const ImVec2 sz = ImGui::CalcTextSize(span.text.c_str());
            if (lineStarted && ImGui::GetItemRectMax().x + sz.x > rightLimit) {
                lineStarted = false;
            }
            if (lineStarted) ImGui::SameLine(0.0f, 0.0f);
            ImGui::TextColored(accentCol, "%s", span.text.c_str());
            if (ImGui::IsItemHovered() && !span.url.empty()) {
                ImGui::SetTooltip("%s", span.url.c_str());
            }
            lineStarted = true;
            continue;
        }

        // Word-by-word wrapping for plain text so long lines never clip horizontally.
        size_t pos = 0;
        while (pos < span.text.size()) {
            size_t end = span.text.find(' ', pos);
            if (end == std::string::npos) end = span.text.size();
            else ++end; // include trailing space
            const std::string word = span.text.substr(pos, end - pos);
            pos = end;
            if (word.empty()) continue;

            const ImVec2 sz = ImGui::CalcTextSize(word.c_str());
            if (lineStarted && ImGui::GetItemRectMax().x + sz.x > rightLimit) {
                lineStarted = false;
            }
            if (lineStarted) ImGui::SameLine(0.0f, 0.0f);
            ImGui::TextUnformatted(word.c_str());
            lineStarted = true;
        }
    }
}

/// Converts common HTML tags to our Markdown subset so HTML snippets render cleanly on the GPU without a WebView.
std::string NormalizeHtmlToMarkdown(const std::string& input) {
    if (input.find('<') == std::string::npos) return input;
    std::string out;
    out.reserve(input.size());
    size_t i = 0;
    while (i < input.size()) {
        if (input[i] != '<') {
            out.push_back(input[i++]);
            continue;
        }
        const size_t close = input.find('>', i + 1);
        if (close == std::string::npos) {
            out.push_back(input[i++]);
            continue;
        }
        std::string tag = input.substr(i + 1, close - i - 1);
        i = close + 1;
        if (tag == "br" || tag == "br/" || tag == "br /") out += "\n";
        else if (tag == "hr" || tag == "hr/" || tag == "hr /") out += "\n---\n";
        else if (tag == "p" || tag == "/p" || tag == "div" || tag == "/div") out += "\n";
        else if (tag == "b" || tag == "/b" || tag == "strong" || tag == "/strong") out += "**";
        else if (tag == "code" || tag == "/code") out += "`";
        else if (tag == "pre") out += "\n```\n";
        else if (tag == "/pre") out += "\n```\n";
        else if (tag == "h1") out += "\n# ";
        else if (tag == "h2") out += "\n## ";
        else if (tag == "h3") out += "\n### ";
        else if (tag == "/h1" || tag == "/h2" || tag == "/h3") out += "\n";
        else if (tag == "li") out += "\n- ";
        else if (tag == "/li" || tag == "ul" || tag == "/ul" || tag == "ol" || tag == "/ol") out += "\n";
        // Other tags (span, style, html, body, etc.) are cleanly stripped.
    }
    return out;
}

} // namespace

void DrawMarkdown(const std::string& text, const float accent[4]) {
    const std::string normalized = NormalizeHtmlToMarkdown(text);
    const UiFonts& fonts = GetFonts();
    const ImVec4 accentCol(accent[0], accent[1], accent[2], 1.0f);
    const ImVec4 codePanel(0.06f, 0.063f, 0.07f, 1.0f);
    const ImVec4 codeBorder(0.18f, 0.19f, 0.21f, 1.0f);

    std::istringstream stream(normalized);
    std::string line;
    bool inCode = false;
    std::string codeLang;
    std::string codeBuffer;
    int codeBlockIndex = 0;

    auto flushCode = [&]() {
        if (codeBuffer.empty() && codeLang.empty()) return;
        ImGui::PushStyleColor(ImGuiCol_ChildBg, codePanel);
        ImGui::PushStyleColor(ImGuiCol_Border, codeBorder);
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 5.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 1.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 8.0f));
        const int idx = codeBlockIndex++;
        const std::string id = "##mdcode_" + std::to_string(idx);
        const float lineH = ImGui::GetTextLineHeight();
        size_t lines = 1;
        for (char c : codeBuffer) {
            if (c == '\n') ++lines;
        }
        const float height = std::min(320.0f, static_cast<float>(lines) * lineH + 40.0f);
        if (ImGui::BeginChild(id.c_str(), ImVec2(0.0f, height), ImGuiChildFlags_Borders)) {
            ImGui::TextDisabled("%s", codeLang.empty() ? "code" : codeLang.c_str());
            ImGui::SameLine();
            if (ImGui::SmallButton(("Copy##cb_" + std::to_string(idx)).c_str())) {
                ImGui::SetClipboardText(codeBuffer.c_str());
            }
            ImGui::Separator();
            if (fonts.mono) ImGui::PushFont(fonts.mono);
            // Read-only multiline input enables true mouse text selection + Ctrl+C on any snippet.
            std::string editableCopy = codeBuffer;
            const std::string inputId = "##code_sel_" + std::to_string(idx);
            ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
            ImGui::InputTextMultiline(
                inputId.c_str(),
                const_cast<char*>(editableCopy.c_str()),
                editableCopy.size() + 1,
                ImVec2(-1.0f, -1.0f),
                ImGuiInputTextFlags_ReadOnly);
            ImGui::PopStyleColor();
            if (fonts.mono) ImGui::PopFont();
        }
        ImGui::EndChild();
        ImGui::PopStyleVar(3);
        ImGui::PopStyleColor(2);
        codeLang.clear();
        codeBuffer.clear();
    };

    while (std::getline(stream, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();

        if (line.starts_with("```")) {
            if (!inCode) {
                inCode = true;
                codeLang = line.substr(3);
                codeBuffer.clear();
            } else {
                inCode = false;
                flushCode();
            }
            continue;
        }

        if (inCode) {
            if (!codeBuffer.empty()) codeBuffer.push_back('\n');
            codeBuffer += line;
            continue;
        }

        if (line == "---" || line == "***") {
            ImGui::Separator();
            continue;
        }

        if (line.starts_with("### ")) {
            ImGui::Spacing();
            if (fonts.bold) ImGui::PushFont(fonts.bold);
            ImGui::TextColored(accentCol, "%s", line.substr(4).c_str());
            if (fonts.bold) ImGui::PopFont();
            continue;
        }
        if (line.starts_with("## ")) {
            ImGui::Spacing();
            if (fonts.bold) ImGui::PushFont(fonts.bold);
            ImGui::TextColored(ImVec4(0.95f, 0.96f, 0.98f, 1.0f), "%s", line.substr(3).c_str());
            if (fonts.bold) ImGui::PopFont();
            ImGui::Separator();
            continue;
        }
        if (line.starts_with("# ")) {
            ImGui::Spacing();
            if (fonts.bold) ImGui::PushFont(fonts.bold);
            ImGui::TextColored(ImVec4(1.0f, 1.0f, 1.0f, 1.0f), "%s", line.substr(2).c_str());
            if (fonts.bold) ImGui::PopFont();
            ImGui::Separator();
            continue;
        }

        if (line.starts_with("> ")) {
            const ImVec2 p = ImGui::GetCursorScreenPos();
            ImGui::GetWindowDrawList()->AddRectFilled(
                ImVec2(p.x, p.y),
                ImVec2(p.x + 3.0f, p.y + ImGui::GetTextLineHeight()),
                ImGui::ColorConvertFloat4ToU32(accentCol));
            ImGui::Indent(12.0f);
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            DrawInlineMarkdown(line.substr(2), accent);
            ImGui::PopStyleColor();
            ImGui::Unindent(12.0f);
            continue;
        }

        if (line.starts_with("- ") || line.starts_with("* ")) {
            ImGui::Bullet();
            ImGui::SameLine(0.0f, 6.0f);
            DrawInlineMarkdown(line.substr(2), accent);
            continue;
        }

        if (line.empty()) {
            ImGui::Spacing();
            continue;
        }

        DrawInlineMarkdown(line, accent);
    }

    if (inCode) flushCode();
}

} // namespace aui
