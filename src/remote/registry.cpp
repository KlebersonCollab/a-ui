#include "remote/registry.h"
#include <stdexcept>

namespace aui {

void OperationRegistry::Register(Operation op) {
    for (Operation& existing : m_operations) {
        if (existing.name == op.name) {
            existing = std::move(op);
            return;
        }
    }
    m_operations.push_back(std::move(op));
}

const Operation* OperationRegistry::Find(const std::string& name) const {
    for (const Operation& op : m_operations) {
        if (op.name == name) return &op;
    }
    return nullptr;
}

Json OperationRegistry::DescribeAll() const {
    Json list = Json::array();
    for (const Operation& op : m_operations) {
        list.push_back({
            {"name", op.name},
            {"description", op.description},
            {"inputSchema", op.inputSchema},
            {"readOnly", op.effect == OperationEffect::Reads},
        });
    }
    return list;
}

Json OperationRegistry::Call(App& app, const std::string& name, const Json& params) const {
    const Operation* op = Find(name);
    if (!op) throw std::runtime_error("Unknown operation: " + name);
    return op->run(app, params);
}

} // namespace aui
