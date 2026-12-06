#include "elaborator.hpp"
#include "compiler/source/sources.hpp"
#include <algorithm>

namespace islang {
Result<CompentRef> Elaborator::elaborate_path(const parser::Path& path, const semantic::LexicalScope& env,
                                              std::optional<CompentRef> inferred_type, bool direct) {
    const auto* base_name = std::get_if<parser::Name>(&parsent[path.base].as);
    auto        base      = inferred_type && base_name && base_name->text == "_"
                                ? Result<CompentRef>{*inferred_type}
                                : elaborate_compent(path.base, env);
    if (!base)
        return base.error();

    return select_members(*base, path.names, env, direct);
}

Result<CompentRef> Elaborator::select_members(CompentRef current, std::span<const parser::Name> names,
                                               const semantic::LexicalScope& env, bool direct) {
    for (std::size_t i = 0; i < names.size(); ++i) {
        const auto& name = names[i];
        auto target = lookup_member(current, name.text, name.span, &env);
        if (!target)
            return missing_member(current, name, &env);
        if (i + 1 == names.size()) {
            const auto id = direct ? target->target : target->retained_name.value_or(target->target);
            auto resolved = direct ? Result<CompentRef>{id} : resolve_name(id, name.span);
            if (!resolved)
                return resolved.error();
            record(name.span, *resolved, OccurrenceRole::reference, target->declaration);
            return *resolved;
        }
        auto resolved = interpret(target->retained_name.value_or(target->target), name.span, Access::normal, name.builtin ? nullptr : &env,
                                  OccurrenceRole::reference, target->declaration);
        if (!resolved)
            return resolved.error();
        current = *resolved;
    }
    return current;
}

Diag Elaborator::unavailable_member(Diag diagnostic, const semantic::LexicalScope& env) {
    if (auto* probe = env.reference_probe())
        probe->unavailable = semantic::UnavailableReference{diagnostic.span};
    return diagnostic;
}

Diag Elaborator::missing_member(CompentRef owner, const parser::Name& name,
                                const semantic::LexicalScope* env) const {
    if (env)
        if (auto* probe = env->reference_probe())
            probe->unavailable = semantic::UnavailableReference{name.span};
    if (const auto* space = std::get_if<Space>(&ctx[owner])) {
        if (auto member = space->private_members.find(name.text); member != space->private_members.end())
            return {DiagId::unknown_member, name.span, "member '" + name.text + "' is private",
                    Severity::error, {{member->second, "mark this binding with 'pub' to export it"}}};
    }
    const auto* bindings = [&]() -> const Bindings* {
        const auto& type = ctx[owner];
        if (const auto* structure = type_if<Struct>(&type)) return &structure->members;
        if (const auto* enumeration = type_if<Enum>(&type)) return &enumeration->members;
        if (const auto* alternative = type_if<Union>(&type)) return &alternative->members;
        return nullptr;
    }();
    if (bindings)
        if (const auto* member = find_binding(*bindings, name.text); member && !member_visible(*member, name.span))
            return {DiagId::unknown_member, name.span, "member '" + name.text + "' is private"};
    auto description = ctx.is_type(owner) ? ctx.describe_type(owner) : ctx.describe_compent(owner);
    return {DiagId::unknown_member, name.span, "unknown member '" + name.text + "' on " + description};
}

bool Elaborator::member_visible(const Binding& binding, Span use) const {
    return !binding.private_module || !sources || *binding.private_module == sources->containing(use).origin;
}

bool Elaborator::field_visible(const Bindings& members, CompentRef field, Span use) const {
    return std::ranges::any_of(members, [&](const Binding& binding) {
        return binding.target == field && member_visible(binding, use);
    });
}

const Binding* Elaborator::lookup_member(CompentRef parent, std::string_view name, Span use,
                                          const semantic::LexicalScope* env) const {
    auto resolve = [&]() -> const Binding* {
        if (env)
            if (const auto* binding = env->guaranteed_member(parent, name))
                return binding;
        const auto& compent = ctx[parent];
        if (auto structure = type_if<Struct>(&compent))
            return find_binding(structure->members, name);
        if (auto union_type = type_if<Union>(&compent))
            return find_binding(union_type->members, name);
        if (auto enum_type = type_if<Enum>(&compent))
            return find_binding(enum_type->members, name);
        if (auto pack = std::get_if<Pack>(&compent))
            return find_binding(pack->members, name);
        if (auto tuple = type_if<Tuple>(&compent))
            return find_binding(tuple->members, name);
        if (auto space = std::get_if<Space>(&compent))
            return find_binding(space->exports, name);
        return nullptr;
    };
    const auto* result = resolve();
    if (result && !member_visible(*result, use))
        return nullptr;
    if (result && env)
        if (auto* probe = env->reference_probe(); probe && probe->members)
            probe->members->try_emplace({parent, std::string(name)}, *result);
    return result;
}
} // namespace islang
