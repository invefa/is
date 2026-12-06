#include "lexical_scope.hpp"
#include <iterator>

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

std::shared_ptr<const Bindings> semantic::LexicalScope::capture_form_call() const {
    const auto* caller = form_call();
    if (!caller)
        return {};
    auto bindings = caller->capture();
    for (auto outer = caller->form_call(); outer; outer = outer->form_call()) {
        auto names = outer->capture();
        bindings.insert(bindings.end(), std::make_move_iterator(names.begin()), std::make_move_iterator(names.end()));
    }
    return std::make_shared<const Bindings>(std::move(bindings));
}

const Binding* semantic::LexicalScope::resolve_at_form_call(std::string_view key) const {
    for (auto caller = form_call(); caller; caller = caller->form_call())
        if (const auto* binding = caller->resolve(key))
            return binding;
    return nullptr;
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
