#pragma once
#include <functional>
#include <json.hpp>
#include <string>
#include <vector>

namespace aui {

using Json = nlohmann::json;

class App;

enum class OperationEffect {
    Reads,
    Changes,
    UsesWindow,
};

/// Single source of truth for every capability of A-UI.
/// The UI, Python mods, CLI, and MCP server all expose and call operations from this registry.
struct Operation {
    std::string name;
    std::string description;
    Json inputSchema; // JSON Schema object
    OperationEffect effect = OperationEffect::Reads;
    std::function<Json(App&, const Json& params)> run;
};

class OperationRegistry {
public:
    void Register(Operation op);
    const std::vector<Operation>& All() const { return m_operations; }
    const Operation* Find(const std::string& name) const;
    Json DescribeAll() const;
    Json Call(App& app, const std::string& name, const Json& params) const;

private:
    std::vector<Operation> m_operations;
};

} // namespace aui
