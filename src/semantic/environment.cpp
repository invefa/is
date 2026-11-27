#include "environment.hpp"

namespace islang {
std::optional<EntityId> lookup(const Bindings& bindings, std::string_view key) {
    for (const auto& [name, id] : bindings)
        if (name == key)
            return id;
    return {};
}

std::optional<EntityId> Environment::resolve(std::string_view key) const {
    for (auto env = this; env; env = env->parent)
        if (auto id = lookup(env->bindings, key))
            return id;
    return {};
}

} // namespace islang
