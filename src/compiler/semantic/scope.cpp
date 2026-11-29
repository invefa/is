#include "scope.hpp"

namespace islang {
const Binding* find_binding(const Bindings& bindings, std::string_view key) {
    for (const auto& binding : bindings)
        if (binding.name == key)
            return &binding;
    return nullptr;
}

std::optional<CompentRef> lookup(const Bindings& bindings, std::string_view key) {
    auto binding = find_binding(bindings, key);
    return binding ? std::optional{binding->target} : std::nullopt;
}

std::optional<CompentRef> semantic::Scope::construction_subject() const {
    for (auto scope = this; scope; scope = scope->parent) {
        if (scope->construction)
            return scope->construction;
        if (scope->exit_target && scope->exit_target->kind == ExitKind::return_)
            break;
    }
    return {};
}

const Binding* semantic::Scope::resolve(std::string_view key) const {
    for (auto env = this; env; env = env->parent)
        if (auto binding = find_binding(env->bindings, key))
            return binding;
    return nullptr;
}

Bindings semantic::Scope::capture() const {
    Bindings captures;
    for (auto env = this; env; env = env->parent)
        captures.insert(captures.end(), env->bindings.begin(), env->bindings.end());
    return captures;
}

} // namespace islang
