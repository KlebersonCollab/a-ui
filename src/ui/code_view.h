#pragma once
#include <string>

namespace aui {

/// GPU-rendered read-only code viewer with monospace font, muted line-number
/// gutter, active-line highlight, and VS Code-style syntax highlighting.
void DrawCodeView(const std::string& id,
                  const std::string& code,
                  const std::string& lang,
                  float width,
                  float height,
                  int activeLine = 0);

/// GPU-rendered unified diff viewer with full-width green/red tinted line
/// backgrounds, old/new line-number gutters, +/- markers, and hunk headers.
void DrawDiffView(const std::string& id,
                  const std::string& diffText,
                  float width,
                  float height);

} // namespace aui
