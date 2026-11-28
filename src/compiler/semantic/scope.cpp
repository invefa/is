#include "scope.hpp"

namespace islang {
std::optional<CompentRef> lookup(const Bindings& bindings, std::string_view key) {
    for (const auto& [name, id] : bindings)
        if (name == key)
            return id;
    return {};
}

std::optional<CompentRef> semantic::Scope::resolve(std::string_view key) const {
    for (auto env = this; env; env = env->parent)
        if (auto id = lookup(env->bindings, key))
            return id;
    return {};
}

Bindings semantic::Scope::capture() const {
    Bindings captures;
    for (auto env = this; env; env = env->parent)
        captures.insert(captures.end(), env->bindings.begin(), env->bindings.end());
    return captures;
}

} // namespace islang
