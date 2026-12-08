#include "elaborator.hpp"
#include "compiler/semantic/eval/eval.hpp"

namespace islang {
const parser::Name* Elaborator::retained_binding(const parser::Declaration& decl,
                                                  const semantic::LexicalScope& env) const {
    if (!decl.label)
        return nullptr;
    auto unwrap = [&](parser::ParsentRef ref) -> const parser::AstNode& {
        while (const auto* group = std::get_if<parser::Group>(&parsent[ref].as)) {
            if (!group->inner)
                break;
            ref = *group->inner;
        }
        return parsent[ref];
    };
    const auto* retain = std::get_if<parser::Retain>(&unwrap(decl.target).as);
    if (!retain || retain->resolve)
        return nullptr;
    const auto* name = std::get_if<parser::Name>(&unwrap(retain->operand).as);
    return name && !name->builtin && (name->text == "_" ||
        (!env.form_call() && name->text == decl.label->text)) ? name : nullptr;
}

Result<CompentRef> Elaborator::complete_binding(CompentRef slot, Span where) {
    auto       item   = pending.find(slot);
    if (auto failure = failed_bindings.find(slot); failure != failed_bindings.end())
        return failure->second;
    const auto target = std::get<Name>(ctx[slot]).target;
    if (target)
        return *target;
    if (item == pending.end())
        return slot;
    if (item->second.active)
        return Diag{DiagId::invalid_operation, where, "cyclic space binding"};

    item->second.active    = true;
    auto        definition = item->second.definition;
    const auto& env        = *item->second.environment;
    const auto mark_visibility = [&](CompentRef id, bool declared) {
        if (item->second.exported)
            ctx.expose_entity(id);
        else if (declared && item->second.private_owner)
            ctx.protect_entity(id, *item->second.private_owner);
    };
    const auto* node       = &parsent[definition];
    while (auto group = std::get_if<parser::Group>(&node->as)) {
        if (!group->inner)
            break;
        node = &parsent[*group->inner];
    }

    auto fn = std::get_if<parser::Fn>(&node->as);
    bool constructed_region = false;
    const auto* self = item->second.retained_binding;
    if (self) {
        if (self->text != "_")
            ctx.bind_name(slot, slot);
        record(self->span, slot, OccurrenceRole::reference, where);
    }
    auto value = item->second.starts_overload ? Result<CompentRef>{ctx.add(Symbol{})} :
        self ? Result<CompentRef>{slot}
                    : fn ? elaborate_fn(*fn, env, node->span, true)
                    : elaborate_compent(definition, env, Access::normal, &constructed_region);
    if (!value)
        return value.error();
    mark_visibility(slot, true);
    const bool declared = fn || constructed_region || std::holds_alternative<parser::Form>(node->as) ||
        std::holds_alternative<parser::Space>(node->as) || std::holds_alternative<parser::Type>(node->as) ||
        std::holds_alternative<parser::Struct>(node->as) || std::holds_alternative<parser::Enum>(node->as) ||
        std::holds_alternative<parser::Union>(node->as);
    mark_visibility(*value, declared);
    if (auto status = check_constraint(item->second.constraint, *value, env); !status)
        return status.error();
    if (item->second.starts_overload || !item->second.overloads.empty()) {
        const auto define = [&](parser::ParsentRef ref) -> Result<std::vector<EntRef>> {
            if (const auto* syntax = std::get_if<parser::Fn>(&parsent[ref].as)) {
                auto id = elaborate_fn(*syntax, env, parsent[ref].span, true);
                if (!id)
                    return id.error();
                return std::vector{EntRef{*id, parsent[ref].span}};
            }
            return overload_inputs(ref, env);
        };
        auto requests = item->second.overloads;
        if (item->second.starts_overload)
            requests.insert(requests.begin(), {definition, where});
        for (const auto& [request, location] : requests) {
            auto candidates = define(request);
            if (!candidates)
                return candidates.error();
            value = extend_overload(*value, *candidates, location);
            if (!value)
                return value.error();
            record(location, *value, OccurrenceRole::binding);
        }
        mark_visibility(*value, true);
    }
    if (item->second.regions && constructed_region && std::holds_alternative<Region>(ctx[*value])) {
        item->second.regions->push_back({*value, node->span});
        space_owned_regions.insert(*value);
    }
    if (item->second.file_scope && constructed_region)
        if (auto status = admit_artifact_region({*value, node->span}); !status)
            return status.error();
    if (*value != slot)
        ctx.bind_name(slot, *value);
    pending.erase(item);
    return *value;
}

Result<CompentRef> Elaborator::interpret(CompentRef id, Span span, Access access,
                                         const semantic::LexicalScope* env,
                                         std::optional<OccurrenceRole> role,
                                         std::optional<Span> declaration) {
    auto resolved = [&]() -> Result<CompentRef> {
        if (access != Access::direct && access != Access::binding_name)
            return resolve_name(id, span, access == Access::normal ? env : nullptr);
        if (auto failure = failed_bindings.find(id); failure != failed_bindings.end())
            return failure->second;
        if (pending.contains(id))
            return complete_binding(id, span);
        return id;
    }();
    if (!resolved)
        return resolved.error();
    if (role)
        record(span, *resolved, *role, declaration);
    if (access == Access::normal && std::holds_alternative<ConstScope>(ctx[*resolved]))
        return force_constscope(*resolved, span);
    return resolved;
}

Result<CompentRef> Elaborator::resolve_name(CompentRef id, Span span, const semantic::LexicalScope* env) {
    std::set<CompentRef> seen;
    while (auto name = std::get_if<Name>(&ctx[id])) {
        if (auto failure = failed_bindings.find(id); failure != failed_bindings.end())
            return failure->second;
        if (!seen.insert(id).second)
            return id;
        if (pending.contains(id)) {
            auto binding = complete_binding(id, span);
            if (!binding)
                return binding.error();
            if (*binding == id)
                return id;
            id = *binding;
            continue;
        }
        if (!name->target) {
            if (env && !name->spelling.empty())
                if (const auto* binding = env->resolve_at_form_call(name->spelling)) {
                    id = binding->target;
                    continue;
                }
            return id;
        }
        id = *name->target;
    }
    return id;
}
} // namespace islang
