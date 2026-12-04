#include "elaborator.hpp"
#include "compiler/semantic/eval/eval.hpp"

namespace islang {
const parser::Name* Elaborator::unbinding(const parser::Declaration& decl) const {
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
    return name && !name->builtin && name->text == decl.label->text ? name : nullptr;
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
    const auto* node       = &parsent[definition];
    while (auto group = std::get_if<parser::Group>(&node->as)) {
        if (!group->inner)
            break;
        node = &parsent[*group->inner];
    }

    auto fn = std::get_if<parser::Fn>(&node->as);
    bool constructed_region = false;
    const auto* self = item->second.unbinding;
    if (self)
        record(self->span, slot, OccurrenceRole::reference, where);
    auto value = self ? Result<CompentRef>{slot}
                    : fn ? elaborate_fn(*fn, env, node->span, true)
                    : elaborate_compent(definition, env, Access::normal, &constructed_region);
    if (!value)
        return value.error();
    if (auto status = check_constraint(item->second.constraint, *value, env); !status)
        return status.error();
    if (item->second.file_scope && constructed_region && std::holds_alternative<Region>(ctx[*value])) {
        auto initial = std::get<Region>(ctx[*value]).initial;
        if (!initial || !is_scalar(ctx.value_basetype(initial->id)))
            return Diag{DiagId::invalid_initializer, node->span,
                        "module region requires a scalar constant initializer"};
        auto constant = eval_constant(*initial);
        if (!constant)
            return constant.error();
        ctx.set_region_initial(*value, EntRef{*constant, initial->span});
        ctx.set_static(*value);
        adopt_region(*value);
    }
    if (*value != slot)
        ctx.bind_name(slot, *value);
    pending.erase(item);
    return *value;
}

Result<CompentRef> Elaborator::interpret(CompentRef id, Span span, Access access,
                                         std::optional<OccurrenceRole> role,
                                         std::optional<Span> declaration) {
    auto resolved = [&]() -> Result<CompentRef> {
        if (access != Access::direct)
            return resolve_name(id, span);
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

Result<CompentRef> Elaborator::resolve_name(CompentRef id, Span span) {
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
        if (!name->target)
            return id;
        id = *name->target;
    }
    return id;
}
} // namespace islang
