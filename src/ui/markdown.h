#pragma once
#include <string>

namespace aui {

/// Renders a clean subset of Markdown directly via Dear ImGui:
/// - Headings (#, ##, ###)
/// - Fenced code blocks (```lang ... ```) with monospace font
/// - Bullet & numbered lists
/// - Blockquotes (> ...)
/// - Horizontal rules (---)
/// - Inline **bold**, `code`, and [link](url) styling
void DrawMarkdown(const std::string& text, const float accent[4]);

} // namespace aui
