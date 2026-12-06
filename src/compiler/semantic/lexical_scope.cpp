#include "lexical_scope.hpp"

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

std::optional<CompentRef> semantic::LexicalScope::construction_subject() const {
    for (auto scope = this; scope; scope = scope->parent) {
        if (scope->construction)
            return scope->construction;
        if (scope->exit_target && scope->exit_target->kind == ExitKind::return_)
            break;
    }
    return {};
}

semantic::ReferenceProbe* semantic::LexicalScope::reference_probe() const {
    for (auto env = this; env && !env->references.definition_boundary; env = env->parent)
        if (env->references.probe)
            return env->references.probe;
    return nullptr;
}

const Binding* semantic::LexicalScope::guaranteed_member(CompentRef owner, std::string_view name) const {
    for (auto env = this; env; env = env->parent) {
        if (const auto* members = env->references.guaranteed_members; members && !members->empty()) {
            const auto binding = members->find({owner, std::string(name)});
            if (binding != members->end())
                return &binding->second;
        }
    }
    return nullptr;
}

const Binding* semantic::LexicalScope::resolve(std::string_view key) const {
    for (auto env = this; env; env = env->parent) {
        if (auto binding = find_binding(env->bindings, key))
            return binding;
        if (env->name_boundary)
            break;
    }
    return nullptr;
}

const semantic::LexicalScope* semantic::LexicalScope::form_call() const {
    for (auto env = this; env; env = env->parent) {
        if (env->form_caller)
            return env->form_caller;
        if (env->name_boundary)
            break;
    }
    return nullptr;
}

const Binding* semantic::LexicalScope::resolve_at_form_call(std::string_view key) const {
    const auto* caller = form_call();
    return caller ? caller->resolve(key) : nullptr;
}

Bindings semantic::LexicalScope::capture() const {
    Bindings captures;
    for (auto env = this; env; env = env->parent) {
        captures.insert(captures.end(), env->bindings.begin(), env->bindings.end());
        if (env->name_boundary)
            break;
    }
    return captures;
}

} // namespace islang
